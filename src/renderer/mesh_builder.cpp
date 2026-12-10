#include "orosmo/renderer/mesh_builder.hpp"

#include "orosmo/renderer/material.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>
#include <string>

namespace orosmo::renderer
{

using core::ErrorCode;
using core::makeError;

MeshBuilder &MeshBuilder::addSphere(const glm::vec3 &radii, const glm::vec4 &color, const glm::vec3 &center, std::uint32_t rings,
                                    std::uint32_t segments)
{
    rings = std::max(rings, 2u);
    segments = std::max(segments, 3u);
    if (lightmapUvs_)
    {
        addSphereBands(radii, color, center, rings, segments);
        return *this;
    }
    const auto first = static_cast<std::uint32_t>(vertices_.size());
    constexpr float kPi = 3.14159265358979323846f;
    for (std::uint32_t r = 0; r <= rings; ++r)
    {
        const float v = static_cast<float>(r) / static_cast<float>(rings);
        const float theta = v * kPi; // 0 : pôle haut
        for (std::uint32_t s = 0; s <= segments; ++s)
        {
            const float u = static_cast<float>(s) / static_cast<float>(segments);
            const float phi = u * 2.0f * kPi;
            const glm::vec3 unit{std::sin(theta) * std::cos(phi), std::cos(theta), -std::sin(theta) * std::sin(phi)};
            // Normale d'un ellipsoïde : direction unité divisée par les demi-axes.
            const glm::vec3 normal = glm::normalize(unit / glm::max(radii, glm::vec3(1.0e-6f)));
            addVertex({center + unit * radii, normal, {u, v}, color});
        }
    }
    const std::uint32_t row = segments + 1;
    for (std::uint32_t r = 0; r < rings; ++r)
    {
        for (std::uint32_t s = 0; s < segments; ++s)
        {
            const std::uint32_t a = first + r * row + s; // haut gauche
            const std::uint32_t b = a + row;             // bas gauche
            if (r + 1 < rings)
                addTriangle(a, b, b + 1);
            if (r > 0)
                addTriangle(a, b + 1, a + 1);
        }
    }
    return *this;
}

// M10 L7c-1 : sphère à UV2 analytiques. Chaque bande de latitude (entre les anneaux r et r + 1) est coupée en deux moitiés de
// longitude ; chaque moitié est un chart, un trapèze à la taille de la bande (largeur : arc de l'anneau, hauteur : arc du méridien),
// avec ses propres sommets (dédoublés aux bords des bandes et à la coupure). Mêmes triangles, positions, normales et uv que sans
// UV2 ; seuls les sommets sont dédoublés.
void MeshBuilder::addSphereBands(const glm::vec3 &radii, const glm::vec4 &color, const glm::vec3 &center, std::uint32_t rings,
                                 std::uint32_t segments)
{
    constexpr float kPi = 3.14159265358979323846f;
    const auto point = [&](std::uint32_t r, std::uint32_t s)
    {
        const float v = static_cast<float>(r) / static_cast<float>(rings);
        const float u = static_cast<float>(s) / static_cast<float>(segments);
        const float theta = v * kPi;
        const float phi = u * 2.0f * kPi;
        const glm::vec3 unit{std::sin(theta) * std::cos(phi), std::cos(theta), -std::sin(theta) * std::sin(phi)};
        const glm::vec3 normal = glm::normalize(unit / glm::max(radii, glm::vec3(1.0e-6f)));
        return MeshVertex{center + unit * radii, normal, {u, v}, color};
    };
    const float ringRadius = 0.5f * (std::abs(radii.x) + std::abs(radii.z)); // rayon horizontal moyen (ellipsoïde)
    const std::uint32_t middle = segments / 2;
    const std::array<std::pair<std::uint32_t, std::uint32_t>, 2> halves{{{0, middle}, {middle, segments}}};
    for (std::uint32_t r = 0; r < rings; ++r)
    {
        const float sinTop = std::sin(static_cast<float>(r) / static_cast<float>(rings) * kPi);
        const float sinBottom = std::sin(static_cast<float>(r + 1) / static_cast<float>(rings) * kPi);
        for (const auto &[s0, s1] : halves)
        {
            const std::uint32_t sMid2 = s0 + s1; // deux fois le milieu, en segments
            const float height = glm::length(point(r + 1, sMid2 / 2).position - point(r, sMid2 / 2).position);
            const std::uint32_t chart = beginChart();
            const std::uint32_t row = s1 - s0 + 1;
            const std::uint32_t first = static_cast<std::uint32_t>(vertices_.size());
            for (std::uint32_t j = 0; j < 2; ++j)
            {
                const float ring = (j == 0 ? sinTop : sinBottom) * ringRadius;
                for (std::uint32_t s = s0; s <= s1; ++s)
                {
                    // Arc de l'anneau depuis le milieu de la moitié ; v vers le bas, comme les uv.
                    const float arc = (static_cast<float>(2 * s) - static_cast<float>(sMid2)) / static_cast<float>(segments) * kPi * ring;
                    addChartVertex(point(r + j, s), chart, {arc, static_cast<float>(j) * height});
                }
            }
            for (std::uint32_t s = 0; s + 1 < row; ++s)
            {
                const std::uint32_t a = first + s; // haut gauche
                const std::uint32_t b = a + row;   // bas gauche
                if (r + 1 < rings)
                    addTriangle(a, b, b + 1);
                if (r > 0)
                    addTriangle(a, b + 1, a + 1);
            }
        }
    }
}

std::uint32_t MeshBuilder::addVertex(const MeshVertex &vertex)
{
    vertices_.push_back(vertex);
    uv2_.emplace_back(0.0f);
    uv2Chart_.push_back(kNoUv2);
    return static_cast<std::uint32_t>(vertices_.size() - 1);
}

std::uint32_t MeshBuilder::addVertex(const MeshVertex &vertex, const glm::vec2 &lightmapUv)
{
    const std::uint32_t index = addVertex(vertex);
    uv2_[index] = lightmapUv;
    uv2Chart_[index] = kGivenUv2;
    return index;
}

MeshBuilder &MeshBuilder::enableLightmapUvs(std::uint32_t packMargin, std::uint32_t resolution)
{
    lightmapUvs_ = true;
    packMargin_ = packMargin;
    resolution_ = resolution;
    return *this;
}

std::uint32_t MeshBuilder::beginChart()
{
    charts_.push_back({glm::vec2(std::numeric_limits<float>::max()), glm::vec2(std::numeric_limits<float>::lowest())});
    return static_cast<std::uint32_t>(charts_.size() - 1);
}

std::uint32_t MeshBuilder::addChartVertex(const MeshVertex &vertex, std::uint32_t chart, const glm::vec2 &local)
{
    const std::uint32_t index = addVertex(vertex);
    uv2_[index] = local;
    uv2Chart_[index] = chart + 1;
    charts_[chart].min = glm::min(charts_[chart].min, local);
    charts_[chart].max = glm::max(charts_[chart].max, local);
    return index;
}

core::Result<std::vector<glm::vec2>> MeshBuilder::lightmapUvs() const
{
    const auto fail = [this](const std::string &why) { return makeError(ErrorCode::kInvalidArgument, "MeshBuilder::lightmapUvs: '" + name_ + "' " + why); };
    if (!lightmapUvs_)
    {
        return fail("has no lightmap UVs (call enableLightmapUvs before adding shapes)");
    }
    if (packMargin_ == 0 || resolution_ < 4 * packMargin_)
    {
        return fail("needs packMargin >= 1 and resolution >= 4 x packMargin");
    }
    bool given = false;
    for (std::size_t v = 0; v < uv2Chart_.size(); ++v)
    {
        if (uv2Chart_[v] == kNoUv2)
        {
            return fail("vertex " + std::to_string(v) + " has no lightmap UV (added before enableLightmapUvs, or without one)");
        }
        given = given || uv2Chart_[v] == kGivenUv2;
    }
    if (given && !charts_.empty())
    {
        return fail("mixes given lightmap UVs and shapes");
    }
    if (given)
    {
        return uv2_;
    }
    // Rangement sur étagères dans [0, 1]², à l'échelle `scale` (UV par mètre) commune ; chaque chart occupe sa boîte plus
    // `margin` de chaque côté (deux charts sont donc à 2 x margin = packMargin texels l'un de l'autre).
    const float margin = static_cast<float>(packMargin_) / (2.0f * static_cast<float>(resolution_));
    std::vector<std::uint32_t> order(charts_.size());
    std::iota(order.begin(), order.end(), 0u);
    const auto extent = [this](std::uint32_t c) { return charts_[c].max - charts_[c].min; };
    std::stable_sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) { return extent(a).y > extent(b).y; });
    std::vector<glm::vec2> origin(charts_.size());
    const auto fits = [&](float scale, bool place)
    {
        float x = 0.0f, y = 0.0f, rowHeight = 0.0f;
        for (const std::uint32_t c : order)
        {
            const glm::vec2 cell = extent(c) * scale + glm::vec2(2.0f * margin);
            if (cell.x > 1.0f)
                return false;
            if (x + cell.x > 1.0f)
            {
                y += rowHeight;
                x = 0.0f;
                rowHeight = 0.0f;
            }
            if (y + cell.y > 1.0f)
                return false;
            if (place)
                origin[c] = {x + margin, y + margin};
            x += cell.x;
            rowHeight = std::max(rowHeight, cell.y);
        }
        return true;
    };
    float largest = 0.0f;
    for (std::uint32_t c = 0; c < charts_.size(); ++c)
        largest = std::max({largest, extent(c).x, extent(c).y});
    if (charts_.empty() || !(largest > 0.0f) || !std::isfinite(largest))
    {
        return fail("has no chart with an area");
    }
    // Plus grande échelle qui tient, par dichotomie (nombre d'étapes fixe : mêmes appels, mêmes UV2).
    float low = 0.0f;
    float high = (1.0f - 2.0f * margin) / largest;
    if (fits(high, false))
    {
        low = high;
    }
    else
    {
        for (int step = 0; step < 48; ++step)
        {
            const float mid = 0.5f * (low + high);
            (fits(mid, false) ? low : high) = mid;
        }
    }
    fits(low, true);
    std::vector<glm::vec2> out(uv2_.size());
    for (std::size_t v = 0; v < uv2_.size(); ++v)
    {
        const std::uint32_t c = uv2Chart_[v] - 1;
        out[v] = glm::clamp(origin[c] + (uv2_[v] - charts_[c].min) * low, glm::vec2(0.0f), glm::vec2(1.0f));
    }
    return out;
}

MeshBuilder &MeshBuilder::addTriangle(std::uint32_t a, std::uint32_t b, std::uint32_t c)
{
    indices_.insert(indices_.end(), {a, b, c});
    return *this;
}

MeshBuilder &MeshBuilder::addQuad(std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d)
{
    indices_.insert(indices_.end(), {a, b, c, a, c, d});
    return *this;
}

MeshBuilder &MeshBuilder::addBox(const glm::vec3 &halfExtents, const glm::vec4 &color, const glm::vec3 &center)
{
    std::array<glm::vec4, 6> colors;
    colors.fill(color);
    return addBox(halfExtents, colors, center);
}

MeshBuilder &MeshBuilder::addBox(const glm::vec3 &halfExtents, const std::array<glm::vec4, 6> &faceColors, const glm::vec3 &center)
{
    // Une face par normale : `u` et `v` couvrent la face, u × v = normale (sommets anti-horaires vus de l'extérieur).
    struct Face
    {
        glm::vec3 normal;
        glm::vec3 u;
        glm::vec3 v;
    };
    static const std::array<Face, 6> kFaces{{
        {{1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, {0.0f, 1.0f, 0.0f}},
        {{-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f}},
        {{0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}},
        {{0.0f, -1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}},
        {{0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}},
        {{0.0f, 0.0f, -1.0f}, {-1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}},
    }};
    for (std::size_t f = 0; f < kFaces.size(); ++f)
    {
        const Face &face = kFaces[f];
        const glm::vec4 &color = faceColors[f];
        const glm::vec3 n = face.normal * halfExtents;
        const glm::vec3 u = face.u * halfExtents;
        const glm::vec3 v = face.v * halfExtents;
        const MeshVertex corners[4] = {{center + n - u - v, face.normal, {0.0f, 1.0f}, color},
                                       {center + n + u - v, face.normal, {1.0f, 1.0f}, color},
                                       {center + n + u + v, face.normal, {1.0f, 0.0f}, color},
                                       {center + n - u + v, face.normal, {0.0f, 0.0f}, color}};
        std::uint32_t index[4];
        if (lightmapUvs_)
        {
            // M10 L7c-1 : une chart par face, à sa taille (mètres), même orientation que les uv.
            const std::uint32_t chart = beginChart();
            const float w = glm::length(u);
            const float h = glm::length(v);
            const glm::vec2 local[4] = {{-w, h}, {w, h}, {w, -h}, {-w, -h}};
            for (int k = 0; k < 4; ++k)
                index[k] = addChartVertex(corners[k], chart, local[k]);
        }
        else
        {
            for (int k = 0; k < 4; ++k)
                index[k] = addVertex(corners[k]);
        }
        addQuad(index[0], index[1], index[2], index[3]);
    }
    return *this;
}

MeshBuilder &MeshBuilder::addPlane(const glm::vec2 &size, const glm::vec4 &color, const glm::vec3 &center, const glm::vec2 &uvScale)
{
    const glm::vec3 normal{0.0f, 1.0f, 0.0f};
    const float x = size.x * 0.5f;
    const float z = size.y * 0.5f;
    // Vu d'au-dessus (+Y), le sens anti-horaire va de +X vers -Z.
    const MeshVertex corners[4] = {{center + glm::vec3(-x, 0.0f, z), normal, {0.0f, uvScale.y}, color},
                                   {center + glm::vec3(x, 0.0f, z), normal, {uvScale.x, uvScale.y}, color},
                                   {center + glm::vec3(x, 0.0f, -z), normal, {uvScale.x, 0.0f}, color},
                                   {center + glm::vec3(-x, 0.0f, -z), normal, {0.0f, 0.0f}, color}};
    std::uint32_t index[4];
    // M10 L7c-1 : une chart (le plan entier, à sa taille), même orientation que les uv.
    const std::uint32_t chart = lightmapUvs_ ? beginChart() : 0;
    for (int k = 0; k < 4; ++k)
    {
        const glm::vec2 local{corners[k].position.x - center.x, corners[k].position.z - center.z};
        index[k] = lightmapUvs_ ? addChartVertex(corners[k], chart, local) : addVertex(corners[k]);
    }
    return addQuad(index[0], index[1], index[2], index[3]);
}

std::vector<glm::vec4> MeshBuilder::computeTangents(std::span<const glm::vec3> positions, std::span<const glm::vec3> normals,
                                                    std::span<const glm::vec2> uvs, std::span<const std::uint32_t> indices)
{
    const std::size_t count = positions.size();
    std::vector<glm::vec3> tangents(count, glm::vec3(0.0f));
    std::vector<glm::vec3> bitangents(count, glm::vec3(0.0f));
    if (normals.size() != count || uvs.size() != count)
    {
        return std::vector<glm::vec4>(count, glm::vec4(1.0f, 0.0f, 0.0f, 1.0f));
    }
    for (std::size_t i = 0; i + 2 < indices.size(); i += 3)
    {
        const std::uint32_t i0 = indices[i];
        const std::uint32_t i1 = indices[i + 1];
        const std::uint32_t i2 = indices[i + 2];
        if (i0 >= count || i1 >= count || i2 >= count)
        {
            continue;
        }
        const glm::vec3 e1 = positions[i1] - positions[i0];
        const glm::vec3 e2 = positions[i2] - positions[i0];
        const glm::vec2 d1 = uvs[i1] - uvs[i0];
        const glm::vec2 d2 = uvs[i2] - uvs[i0];
        const float det = d1.x * d2.y - d2.x * d1.y;
        if (std::fabs(det) < 1e-12f)
        {
            continue; // uv dégénérés : ce triangle ne donne pas de direction
        }
        const float r = 1.0f / det;
        const glm::vec3 t = (e1 * d2.y - e2 * d1.y) * r;
        const glm::vec3 b = (e2 * d1.x - e1 * d2.x) * r;
        for (const std::uint32_t v : {i0, i1, i2})
        {
            tangents[v] += t;
            bitangents[v] += b;
        }
    }
    std::vector<glm::vec4> result(count);
    for (std::size_t v = 0; v < count; ++v)
    {
        const glm::vec3 n = glm::length(normals[v]) > 0.0f ? glm::normalize(normals[v]) : glm::vec3(0.0f, 1.0f, 0.0f);
        glm::vec3 t = tangents[v] - n * glm::dot(n, tangents[v]); // Gram-Schmidt
        if (glm::length(t) < 1e-6f)
        {
            // Perpendiculaire quelconque, choisie de façon stable : l'axe le moins aligné avec la normale.
            const glm::vec3 axis = std::fabs(n.x) < 0.9f ? glm::vec3(1.0f, 0.0f, 0.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
            t = axis - n * glm::dot(n, axis);
        }
        // Mise à l'échelle par la plus grande composante avant la normalisation : dot(t, t) ne déborde pas en float (revue PR #37).
        const float largest = std::max({std::fabs(t.x), std::fabs(t.y), std::fabs(t.z)});
        t = glm::normalize(t / largest);
        const float w = glm::dot(glm::cross(n, t), bitangents[v]) < 0.0f ? -1.0f : 1.0f;
        result[v] = glm::vec4(t, w);
    }
    return result;
}

core::Result<MeshData> MeshBuilder::build() const
{
    if (indices_.empty() || indices_.size() % 3 != 0)
    {
        return makeError(ErrorCode::kInvalidArgument, "MeshBuilder::build: '" + name_ + "' needs whole triangles (" +
                                                          std::to_string(indices_.size()) + " indices)");
    }
    for (const std::uint32_t index : indices_)
    {
        if (index >= vertices_.size())
        {
            return makeError(ErrorCode::kInvalidArgument, "MeshBuilder::build: '" + name_ + "' index " + std::to_string(index) +
                                                              " is out of range (" + std::to_string(vertices_.size()) + " vertices)");
        }
    }
    MeshData data;
    data.name = name_;
    data.indices = indices_;
    if (lightmapUvs_)
    {
        auto uv2 = lightmapUvs();
        if (!uv2)
        {
            return std::unexpected(uv2.error());
        }
        data.lightmapUvs.reserve(uv2->size() * 2);
        for (const glm::vec2 &uv : *uv2)
        {
            data.lightmapUvs.insert(data.lightmapUvs.end(), {uv.x, uv.y});
        }
    }
    if (layout_ == MeshLayout::kColored)
    {
        data.attributeSizes = {3, 3, 3};
        data.vertices.reserve(vertices_.size() * 9);
        for (const MeshVertex &v : vertices_)
        {
            data.vertices.insert(data.vertices.end(), {v.position.x, v.position.y, v.position.z, v.normal.x, v.normal.y, v.normal.z, v.color.r,
                                                       v.color.g, v.color.b});
        }
        return data;
    }
    std::vector<glm::vec3> positions;
    std::vector<glm::vec3> normals;
    std::vector<glm::vec2> uvs;
    positions.reserve(vertices_.size());
    normals.reserve(vertices_.size());
    uvs.reserve(vertices_.size());
    for (const MeshVertex &v : vertices_)
    {
        positions.push_back(v.position);
        normals.push_back(v.normal);
        uvs.push_back(v.uv);
    }
    const std::vector<glm::vec4> tangents = computeTangents(positions, normals, uvs, indices_);
    data.attributeSizes.assign(kPbrVertexAttributeSizes.begin(), kPbrVertexAttributeSizes.end());
    data.vertices.reserve(vertices_.size() * kPbrVertexFloats);
    for (std::size_t i = 0; i < vertices_.size(); ++i)
    {
        const MeshVertex &v = vertices_[i];
        const glm::vec4 &t = tangents[i];
        data.vertices.insert(data.vertices.end(), {v.position.x, v.position.y, v.position.z, v.normal.x, v.normal.y, v.normal.z, v.uv.x, v.uv.y,
                                                   t.x, t.y, t.z, t.w, v.color.r, v.color.g, v.color.b, v.color.a});
    }
    return data;
}

core::Result<Mesh> MeshBuilder::create(rhi::Device &device) const
{
    auto data = build();
    if (!data)
    {
        return std::unexpected(data.error());
    }
    return Mesh::create(device, *data);
}

} // namespace orosmo::renderer
