// M10 L7c-6 : formes de test avec UV2 (MeshBuilder, L7c-1), communes aux suites « lightmap/bake » et « renderer/lightmap/gpu ».
#pragma once

#include <doctest/doctest.h>

#include <orosmo/renderer/lightmap_atlas.hpp>
#include <orosmo/renderer/mesh_builder.hpp>

#include "support/result_support.hpp"

#include <cmath>
#include <cstdint>
#include <vector>

namespace tests
{

// Géométrie d'une forme de MeshBuilder avec ses UV2 analytiques, gardée vivante pour les spans de l'instance.
struct LightmapShape
{
    std::vector<glm::vec3> positions;
    std::vector<glm::vec3> normals;
    std::vector<glm::vec2> uv2; // vide : forme sans UV2 (elle occulte, sans lightmap)
    std::vector<std::uint32_t> indices;

    orosmo::renderer::LightmapAtlasInstance instance(const glm::mat4 &transform = glm::mat4(1.0f)) const
    {
        orosmo::renderer::LightmapAtlasInstance out;
        out.positions = positions;
        out.normals = normals;
        out.lightmapUvs = uv2;
        out.indices = indices;
        out.transform = transform;
        return out;
    }

    // UV2 du point `point` (espace objet) : celle du triangle qui le contient (à 1 mm près), interpolée ; REQUIRE s'il n'y en a pas.
    glm::vec2 uv2At(const glm::vec3 &point) const
    {
        for (std::size_t t = 0; t + 2 < indices.size(); t += 3)
        {
            const glm::dvec3 a = positions[indices[t]], b = positions[indices[t + 1]], c = positions[indices[t + 2]];
            const glm::dvec3 n = glm::cross(b - a, c - a);
            const double area2 = glm::dot(n, n);
            if (area2 <= 0.0)
            {
                continue;
            }
            const glm::dvec3 p = glm::dvec3(point);
            if (std::abs(glm::dot(p - a, n)) > 1e-3 * std::sqrt(area2))
            {
                continue; // hors du plan du triangle
            }
            const double wb = glm::dot(glm::cross(p - a, c - a), n) / area2;
            const double wc = glm::dot(glm::cross(b - a, p - a), n) / area2;
            const double wa = 1.0 - wb - wc;
            if (wa < -1e-6 || wb < -1e-6 || wc < -1e-6)
            {
                continue;
            }
            return glm::vec2(glm::dvec2(uv2[indices[t]]) * wa + glm::dvec2(uv2[indices[t + 1]]) * wb +
                             glm::dvec2(uv2[indices[t + 2]]) * wc);
        }
        FAIL("no triangle of the shape contains the point");
        return glm::vec2(0.0f);
    }
};

inline LightmapShape lightmapShape(const orosmo::renderer::MeshBuilder &builder)
{
    LightmapShape shape;
    for (const orosmo::renderer::MeshVertex &v : builder.vertices())
    {
        shape.positions.push_back(v.position);
        shape.normals.push_back(v.normal);
    }
    if (builder.lightmapUvsEnabled())
    {
        shape.uv2 = valueOf(builder.lightmapUvs());
    }
    shape.indices = builder.indices();
    return shape;
}

// Translation exacte (pas de sinus : mêmes octets partout).
inline glm::mat4 exactTranslation(const glm::vec3 &origin)
{
    return glm::mat4(glm::vec4(1, 0, 0, 0), glm::vec4(0, 1, 0, 0), glm::vec4(0, 0, 1, 0), glm::vec4(origin, 1.0f));
}

} // namespace tests
