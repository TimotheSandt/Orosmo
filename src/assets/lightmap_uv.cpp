#include "orosmo/assets/lightmap_uv.hpp"

#include "orosmo/core/log.hpp"

#include <xatlas.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <numeric>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace orosmo::assets
{

using core::ErrorCode;
using core::makeError;

namespace
{

// cos(x) pour x dans [0, pi] par sa série de Taylor (seulement + * /, avec -ffp-contract=off) : même valeur sur toutes les
// plateformes, contrairement à std::cos.
double cosine(double x)
{
    double term = 1.0;
    double sum = 1.0;
    const double x2 = x * x;
    for (int k = 1; k <= 30; ++k)
    {
        term = -term * x2 / static_cast<double>((2 * k - 1) * (2 * k));
        sum += term;
    }
    return sum;
}

core::Result<> checkPrimitive(const MeshPrimitive &p)
{
    const std::size_t n = p.positions.size();
    if (n == 0 || p.indices.empty() || p.indices.size() % 3 != 0)
    {
        return makeError(ErrorCode::kInvalidArgument, "generateLightmapUvs: empty primitive or indices not a multiple of 3");
    }
    if (n > std::numeric_limits<std::uint32_t>::max() || p.indices.size() > std::numeric_limits<std::uint32_t>::max())
    {
        return makeError(ErrorCode::kInvalidArgument, "generateLightmapUvs: too many vertices or indices");
    }
    const auto sized = [n](std::size_t count) { return count == 0 || count == n; };
    if (!sized(p.normals.size()) || !sized(p.tangents.size()) || !sized(p.uv0.size()) || !sized(p.uv1.size()) || !sized(p.colors.size()) ||
        !sized(p.joints.size()) || !sized(p.weights.size()))
    {
        return makeError(ErrorCode::kInvalidArgument, "generateLightmapUvs: an attribute does not have one value per position");
    }
    if (std::ranges::any_of(p.indices, [n](std::uint32_t i) { return i >= n; }))
    {
        return makeError(ErrorCode::kInvalidArgument, "generateLightmapUvs: index out of the vertices");
    }
    if (std::ranges::any_of(p.positions,
                            [](const core::Vec3 &v) { return !std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z); }))
    {
        return makeError(ErrorCode::kInvalidArgument, "generateLightmapUvs: a position is not finite");
    }
    return {};
}

core::Result<> checkOptions(const LightmapUvOptions &o)
{
    if (!(o.hardAngle > 0.0f && o.hardAngle <= 180.0f) || !(o.angleError >= 0.0f) || !(o.areaError >= 0.0f) ||
        !std::isfinite(o.angleError) || !std::isfinite(o.areaError) || o.resolution < 16 || o.resolution > 16384 ||
        o.packMargin > o.resolution / 4)
    {
        return makeError(ErrorCode::kInvalidArgument,
                         "generateLightmapUvs: hardAngle must be in ]0, 180], angleError and areaError finite and >= 0, "
                         "resolution in [16, 16384] and packMargin at most resolution / 4");
    }
    return {};
}

std::uint32_t findRoot(std::vector<std::uint32_t> &parent, std::uint32_t i)
{
    while (parent[i] != i)
    {
        parent[i] = parent[parent[i]];
        i = parent[i];
    }
    return i;
}

void unite(std::vector<std::uint32_t> &parent, std::uint32_t a, std::uint32_t b)
{
    a = findRoot(parent, a);
    b = findRoot(parent, b);
    if (a != b)
    {
        parent[std::max(a, b)] = std::min(a, b); // le plus petit coin représente le groupe : indépendant de l'ordre des unions
    }
}

// Normale de chaque coin de triangle (3 par face) : somme des normales (pondérées par l'aire) des faces de son groupe de lissage.
// Deux faces voisines par une arête sont dans le même groupe autour de chacun de ses deux sommets si l'angle entre elles ne
// dépasse pas `hardAngle`. Les sommets sont soudés par position exacte (les coutures d'UV0 ou de normales du fichier ne
// comptent pas : seule la géométrie décide, comme dans Unity).
std::vector<core::Vec3> cornerNormals(const MeshPrimitive &p, float hardAngle)
{
    const std::size_t faces = p.indices.size() / 3;
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> buckets; // empreinte de la position -> positions soudées
    std::vector<std::uint32_t> weld(p.positions.size());
    std::vector<std::uint32_t> firstOf; // sommet représentant de chaque position soudée
    for (std::size_t v = 0; v < p.positions.size(); ++v)
    {
        const core::Vec3 &q = p.positions[v];
        // +0.0 pour que -0 et 0 soient la même position.
        const std::array<std::uint32_t, 3> bits{std::bit_cast<std::uint32_t>(q.x + 0.0f), std::bit_cast<std::uint32_t>(q.y + 0.0f),
                                                std::bit_cast<std::uint32_t>(q.z + 0.0f)};
        const std::uint64_t key = (static_cast<std::uint64_t>(bits[0]) * 0x9E3779B97F4A7C15ull) ^
                                  (static_cast<std::uint64_t>(bits[1]) << 21) ^
                                  (static_cast<std::uint64_t>(bits[2]) * 0xC2B2AE3D27D4EB4Full);
        auto &bucket = buckets[key];
        const auto same = std::ranges::find_if(bucket, [&](std::uint32_t w) { return p.positions[firstOf[w]] == q; });
        if (same != bucket.end())
        {
            weld[v] = *same;
            continue;
        }
        weld[v] = static_cast<std::uint32_t>(firstOf.size());
        bucket.push_back(weld[v]);
        firstOf.push_back(static_cast<std::uint32_t>(v));
    }
    std::vector<core::Vec3> faceNormal(faces);
    std::vector<core::Vec3> faceUnit(faces, core::Vec3(0.0f));
    for (std::size_t f = 0; f < faces; ++f)
    {
        const core::Vec3 &a = p.positions[p.indices[3 * f]];
        faceNormal[f] = glm::cross(p.positions[p.indices[3 * f + 1]] - a, p.positions[p.indices[3 * f + 2]] - a);
        const float len2 = glm::dot(faceNormal[f], faceNormal[f]);
        if (len2 > 0.0f && std::isfinite(len2))
        {
            faceUnit[f] = faceNormal[f] / std::sqrt(len2);
        }
    }
    // Arêtes : (position soudée la plus petite, la plus grande) -> (coin de la plus petite, coin de la plus grande) de chaque face.
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::vector<std::pair<std::uint32_t, std::uint32_t>>> edges;
    for (std::uint32_t f = 0; f < faces; ++f)
    {
        for (std::uint32_t k = 0; k < 3; ++k)
        {
            const std::uint32_t c0 = 3 * f + k;
            const std::uint32_t c1 = 3 * f + (k + 1) % 3;
            const std::uint32_t w0 = weld[p.indices[c0]];
            const std::uint32_t w1 = weld[p.indices[c1]];
            if (w0 == w1)
            {
                continue;
            }
            edges[{std::min(w0, w1), std::max(w0, w1)}].emplace_back(w0 < w1 ? c0 : c1, w0 < w1 ? c1 : c0);
        }
    }
    const double kPi = 3.14159265358979323846;
    const float cosLimit = static_cast<float>(cosine(static_cast<double>(hardAngle) * kPi / 180.0));
    std::vector<std::uint32_t> parent(3 * faces);
    std::iota(parent.begin(), parent.end(), 0u);
    for (const auto &[edge, corners] : edges)
    {
        for (std::size_t i = 0; i < corners.size(); ++i)
        {
            for (std::size_t j = i + 1; j < corners.size(); ++j)
            {
                const std::uint32_t f = corners[i].first / 3;
                const std::uint32_t g = corners[j].first / 3;
                const bool degenerate = faceUnit[f] == core::Vec3(0.0f) || faceUnit[g] == core::Vec3(0.0f);
                if (!degenerate && glm::dot(faceUnit[f], faceUnit[g]) >= cosLimit)
                {
                    unite(parent, corners[i].first, corners[j].first);
                    unite(parent, corners[i].second, corners[j].second);
                }
            }
        }
    }
    // Sommes dans l'ordre des coins : le résultat ne dépend pas de l'ordre des unions.
    std::vector<core::Vec3> sum(3 * faces, core::Vec3(0.0f));
    for (std::uint32_t c = 0; c < 3 * faces; ++c)
    {
        sum[findRoot(parent, c)] += faceNormal[c / 3];
    }
    std::vector<core::Vec3> out(3 * faces);
    for (std::uint32_t c = 0; c < 3 * faces; ++c)
    {
        const core::Vec3 &s = sum[findRoot(parent, c)];
        const float len2 = glm::dot(s, s);
        out[c] = len2 > 0.0f && std::isfinite(len2)
                     ? s / std::sqrt(len2)
                     : (faceUnit[c / 3] == core::Vec3(0.0f) ? core::Vec3(0.0f, 1.0f, 0.0f) : faceUnit[c / 3]);
    }
    return out;
}

struct AtlasDeleter
{
    void operator()(xatlas::Atlas *atlas) const noexcept { xatlas::Destroy(atlas); }
};

struct Unwrap
{
    std::vector<std::uint32_t> source;  // sommet d'origine de chaque nouveau sommet
    std::vector<core::Vec2> uv;         // UV2 de chaque nouveau sommet
    std::vector<std::uint32_t> indices; // nouveaux triangles (même ordre)
    std::uint32_t chartCount = 0;
    std::uint32_t atlasSize = 0;
};

core::Result<Unwrap> unwrap(const MeshPrimitive &p, const std::vector<core::Vec3> &normals, const LightmapUvOptions &options, float maxCost)
{
    const std::size_t corners = p.indices.size();
    // Un sommet par coin : xatlas soude lui-même les positions égales ; les normales de coin portent les arêtes vives.
    std::vector<core::Vec3> positions(corners);
    std::vector<std::uint32_t> order(corners);
    for (std::size_t c = 0; c < corners; ++c)
    {
        positions[c] = p.positions[p.indices[c]];
        order[c] = static_cast<std::uint32_t>(c);
    }
    std::unique_ptr<xatlas::Atlas, AtlasDeleter> atlas(xatlas::Create());
    xatlas::MeshDecl decl;
    decl.vertexPositionData = positions.data();
    decl.vertexPositionStride = sizeof(core::Vec3);
    decl.vertexNormalData = normals.data();
    decl.vertexNormalStride = sizeof(core::Vec3);
    decl.vertexCount = static_cast<std::uint32_t>(corners);
    decl.indexData = order.data();
    decl.indexCount = static_cast<std::uint32_t>(corners);
    decl.indexFormat = xatlas::IndexFormat::UInt32;
    if (const xatlas::AddMeshError added = xatlas::AddMesh(atlas.get(), decl, 1); added != xatlas::AddMeshError::Success)
    {
        return makeError(ErrorCode::kUnknown,
                         std::string("generateLightmapUvs: xatlas refused the mesh (") + xatlas::StringForEnum(added) + ")");
    }
    xatlas::ChartOptions chart;
    chart.maxCost = maxCost;
    chart.normalSeamWeight = 2000.0f; // > 1000 : les arêtes vives (normales de coin différentes) sont toujours des coutures
    xatlas::PackOptions pack;
    pack.padding = options.packMargin;
    pack.resolution = options.resolution;
    pack.bilinear = true;
    xatlas::Generate(atlas.get(), chart, pack);
    if (atlas->meshCount != 1 || atlas->atlasCount != 1 || atlas->chartCount == 0 || atlas->width == 0 || atlas->height == 0)
    {
        return makeError(ErrorCode::kInvalidArgument, "generateLightmapUvs: no chart could be made (degenerate triangles only?)");
    }
    const xatlas::Mesh &mesh = atlas->meshes[0];
    if (mesh.indexCount != corners)
    {
        return makeError(ErrorCode::kUnknown, "generateLightmapUvs: xatlas changed the number of triangles");
    }
    Unwrap out;
    out.chartCount = atlas->chartCount;
    out.atlasSize = std::max(atlas->width, atlas->height);
    const float scale = 1.0f / static_cast<float>(out.atlasSize);
    // Un nouveau sommet par (sommet d'origine, UV2) : dans un chart, un sommet partagé garde un seul indice.
    std::map<std::tuple<std::uint32_t, std::uint32_t, std::uint32_t>, std::uint32_t> made;
    out.indices.reserve(corners);
    for (std::uint32_t i = 0; i < mesh.indexCount; ++i)
    {
        const xatlas::Vertex &v = mesh.vertexArray[mesh.indexArray[i]];
        if (v.xref >= corners)
        {
            return makeError(ErrorCode::kUnknown, "generateLightmapUvs: xatlas returned an unknown vertex");
        }
        const std::uint32_t source = p.indices[v.xref];
        const core::Vec2 uv = v.atlasIndex < 0
                                  ? core::Vec2(0.0f)
                                  : glm::clamp(core::Vec2(v.uv[0] * scale, v.uv[1] * scale), core::Vec2(0.0f), core::Vec2(1.0f));
        const auto key = std::make_tuple(source, std::bit_cast<std::uint32_t>(uv.x), std::bit_cast<std::uint32_t>(uv.y));
        const auto [it, added] = made.try_emplace(key, static_cast<std::uint32_t>(out.source.size()));
        if (added)
        {
            out.source.push_back(source);
            out.uv.push_back(uv);
        }
        out.indices.push_back(it->second);
    }
    return out;
}

template <typename T> std::vector<T> remap(const std::vector<T> &from, const std::vector<std::uint32_t> &source)
{
    std::vector<T> to;
    if (from.empty())
    {
        return to;
    }
    to.reserve(source.size());
    for (const std::uint32_t s : source)
    {
        to.push_back(from[s]);
    }
    return to;
}

} // namespace

UvDistortion measureUvDistortion(std::span<const core::Vec3> positions, std::span<const core::Vec2> uvs,
                                 std::span<const std::uint32_t> indices)
{
    UvDistortion out;
    if (positions.size() != uvs.size())
    {
        return {1.0f, 1.0f};
    }
    const auto valid = [&](std::size_t t)
    { return indices[t] < positions.size() && indices[t + 1] < positions.size() && indices[t + 2] < positions.size(); };
    double area3 = 0.0;
    double areaUv = 0.0;
    for (std::size_t t = 0; t + 2 < indices.size(); t += 3)
    {
        if (!valid(t))
        {
            continue;
        }
        const glm::dvec3 p0(positions[indices[t]]), p1(positions[indices[t + 1]]), p2(positions[indices[t + 2]]);
        const glm::dvec2 u0(uvs[indices[t]]), u1(uvs[indices[t + 1]]), u2(uvs[indices[t + 2]]);
        area3 += 0.5 * glm::length(glm::cross(p1 - p0, p2 - p0));
        const glm::dvec2 a = u1 - u0, b = u2 - u0;
        areaUv += 0.5 * std::abs(a.x * b.y - a.y * b.x);
    }
    if (!(area3 > 0.0) || !(areaUv > 0.0))
    {
        return {area3 > 0.0 ? 1.0f : 0.0f, area3 > 0.0 ? 1.0f : 0.0f};
    }
    const double global = areaUv / area3;
    double angle = 0.0;
    double area = 0.0;
    for (std::size_t t = 0; t + 2 < indices.size(); t += 3)
    {
        if (!valid(t))
        {
            continue;
        }
        const glm::dvec3 p0(positions[indices[t]]), p1(positions[indices[t + 1]]), p2(positions[indices[t + 2]]);
        const glm::dvec3 e1 = p1 - p0, e2 = p2 - p0;
        const double l1 = glm::length(e1);
        const double a3 = 0.5 * glm::length(glm::cross(e1, e2));
        if (!(l1 > 0.0) || !(a3 > 0.0))
        {
            continue;
        }
        // Repère du triangle : q1 = (l1, 0), q2 = (qx, qy) ; jacobienne J telle que J q1 = t1 et J q2 = t2.
        const double qx = glm::dot(e2, e1 / l1);
        const double qy = 2.0 * a3 / l1;
        const glm::dvec2 t1 = glm::dvec2(uvs[indices[t + 1]]) - glm::dvec2(uvs[indices[t]]);
        const glm::dvec2 t2 = glm::dvec2(uvs[indices[t + 2]]) - glm::dvec2(uvs[indices[t]]);
        const double j00 = t1.x / l1, j10 = t1.y / l1;
        const double j01 = (t2.x - j00 * qx) / qy, j11 = (t2.y - j10 * qx) / qy;
        const double f = j00 * j00 + j01 * j01 + j10 * j10 + j11 * j11;
        const double d = std::abs(j00 * j11 - j01 * j10);
        const double big = std::sqrt(f + 2.0 * d);
        const double small = std::sqrt(std::max(f - 2.0 * d, 0.0));
        const double s1 = 0.5 * (big + small);
        const double s2 = 0.5 * (big - small);
        const double conformal = s2 > 0.0 ? std::min(s1 / s2 - 1.0, 1.0) : 1.0;
        const double ratio = d > 0.0 ? std::min(std::abs(d / global - 1.0), 1.0) : 1.0;
        angle += conformal * a3;
        area += ratio * a3;
    }
    out.angleError = static_cast<float>(angle / area3);
    out.areaError = static_cast<float>(area / area3);
    return out;
}

core::Result<LightmapUvReport> generateLightmapUvs(MeshPrimitive &primitive, const LightmapUvOptions &options)
{
    if (auto ok = checkPrimitive(primitive); !ok)
    {
        return std::unexpected(ok.error());
    }
    if (auto ok = checkOptions(options); !ok)
    {
        return std::unexpected(ok.error());
    }
    const std::vector<core::Vec3> normals = cornerNormals(primitive, options.hardAngle);
    // Coût de croissance des charts de xatlas (2 par défaut) : divisé par deux à chaque essai, des charts plus petits et moins
    // déformés.
    constexpr std::array<float, kLightmapUvAttempts> kMaxCost{2.0f, 1.0f, 0.5f, 0.25f};
    LightmapUvReport report;
    Unwrap kept;
    for (std::uint32_t attempt = 0; attempt < kLightmapUvAttempts; ++attempt)
    {
        auto made = unwrap(primitive, normals, options, kMaxCost[attempt]);
        if (!made)
        {
            return std::unexpected(made.error());
        }
        std::vector<core::Vec3> positions = remap(primitive.positions, made->source);
        const UvDistortion distortion = measureUvDistortion(positions, made->uv, made->indices);
        report.attempts = attempt + 1;
        report.chartCount = made->chartCount;
        report.atlasSize = made->atlasSize;
        report.distortion = distortion;
        kept = std::move(*made);
        if (distortion.angleError <= options.angleError && distortion.areaError <= options.areaError)
        {
            break;
        }
    }
    MeshPrimitive out;
    out.positions = remap(primitive.positions, kept.source);
    out.normals = remap(primitive.normals, kept.source);
    out.tangents = remap(primitive.tangents, kept.source);
    out.uv0 = remap(primitive.uv0, kept.source);
    out.uv1 = std::move(kept.uv);
    out.colors = remap(primitive.colors, kept.source);
    out.joints = remap(primitive.joints, kept.source);
    out.weights = remap(primitive.weights, kept.source);
    out.indices = std::move(kept.indices);
    out.material = primitive.material;
    out.boundsMin = primitive.boundsMin;
    out.boundsMax = primitive.boundsMax;
    primitive = std::move(out);
    return report;
}

core::Result<ModelLightmapUvReport> generateModelLightmapUvs(Model &model, const LightmapUvOptions &options, std::string_view who)
{
    const auto where = [](std::size_t m, std::size_t p) { return "mesh " + std::to_string(m) + ", primitive " + std::to_string(p); };
    const auto wanted = [](const MeshPrimitive &primitive) { return !primitive.indices.empty() && primitive.uv1.empty(); };
    // Entrée invalide en soi : refusée avant tout dépliage (le modèle reste tel quel).
    if (auto ok = checkOptions(options); !ok)
    {
        return std::unexpected(ok.error());
    }
    for (std::size_t m = 0; m < model.meshes.size(); ++m)
    {
        for (std::size_t p = 0; p < model.meshes[m].primitives.size(); ++p)
        {
            if (const MeshPrimitive &primitive = model.meshes[m].primitives[p]; wanted(primitive))
            {
                if (auto ok = checkPrimitive(primitive); !ok)
                {
                    return makeError(ok.error().code, where(m, p) + ": " + ok.error().message);
                }
            }
        }
    }
    // Une primitive refusée par le dépliage (dégénérée, refus de xatlas) reste sans UV2 ; les suivantes sont dépliées.
    ModelLightmapUvReport report;
    for (std::size_t m = 0; m < model.meshes.size(); ++m)
    {
        for (std::size_t p = 0; p < model.meshes[m].primitives.size(); ++p)
        {
            MeshPrimitive &primitive = model.meshes[m].primitives[p];
            if (!wanted(primitive))
            {
                continue;
            }
            if (auto unwrapped = generateLightmapUvs(primitive, options); !unwrapped)
            {
                report.refused.push_back({m, p, unwrapped.error().message});
                continue;
            }
            ++report.generated;
        }
    }
    if (!report.refused.empty())
    {
        std::string list;
        for (const RefusedLightmapUvPrimitive &r : report.refused)
        {
            list += (list.empty() ? "" : "; ") + where(r.mesh, r.primitive);
            if (const std::string &name = model.meshes[r.mesh].name; !name.empty())
            {
                list += " (\"" + name + "\")";
            }
            list += ": " + r.reason;
        }
        LOG_WARNING(who.empty() ? std::string("model") : std::string(who), ": generateLightmapUvs: ", report.refused.size(),
                    " primitive(s) left without lightmap UVs ", "(they hide and bounce the light of the bake but get no place, G1094), ",
                    report.generated, " unwrapped: ", list);
    }
    return report;
}

} // namespace orosmo::assets
