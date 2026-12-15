// M10 L8 (G621) : boîte englobante d'un modèle posé (anim::poseBoundsParts, anim::poseBounds) : elle contient chaque sommet déformé
// par le skinning de référence (CPU), au repos comme posé, même quand la pose sort de la sphère au repos. Sans GPU.
#include <doctest/doctest.h>

#include "app/animated_arm.hpp"

#include <orosmo/anim/pose.hpp>
#include <orosmo/anim/pose_bounds.hpp>
#include <orosmo/anim/skinning.hpp>
#include <orosmo/renderer/culling.hpp>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <vector>

namespace an = orosmo::anim;
namespace as = orosmo::assets;

namespace
{

// Sommets déformés (repère du modèle) de la primitive du bras pour la pose `pose`, par le skinning de référence.
std::vector<glm::vec3> skinnedPositions(const as::Model &model, const an::Pose &pose)
{
    const auto world = an::worldMatrices(an::nodeParents(model), pose);
    REQUIRE(world.has_value());
    const std::vector<orosmo::core::Mat4> palette = an::jointPalette(model.skins[0], *world, 0);
    const as::MeshPrimitive &prim = model.meshes[0].primitives[0];
    std::vector<glm::vec3> out;
    for (std::size_t v = 0; v < prim.positions.size(); ++v)
    {
        glm::vec4 p(0.0f);
        for (int k = 0; k < 4; ++k)
        {
            p += prim.weights[v][k] * (palette[prim.joints[v][k]] * glm::vec4(prim.positions[v], 1.0f));
        }
        // Comme skin.comp / skinVertices : la position seule (w écarté, il vaut la somme des poids), puis le monde du nœud du maillage
        // (le RenderModel).
        out.emplace_back((*world)[0] * glm::vec4(glm::vec3(p), 1.0f));
    }
    return out;
}

bool inside(const orosmo::renderer::Aabb &box, const glm::vec3 &p)
{
    const float e = 1e-4f;
    return p.x >= box.min.x - e && p.y >= box.min.y - e && p.z >= box.min.z - e && p.x <= box.max.x + e && p.y <= box.max.y + e &&
           p.z <= box.max.z + e;
}

} // namespace

TEST_SUITE("anim/pose-bounds")
{
    TEST_CASE("poseBounds contains every skinned vertex, at rest and posed far outside the rest sphere (M10 L8, G621)")
    {
        as::Model model = tests::makeArm39();
        const std::vector<an::PoseBoundsPart> parts = an::poseBoundsParts(model);
        CHECK(parts.size() == 2); // un par os
        an::Pose pose = an::restPose(model);
        const auto rest = an::worldMatrices(an::nodeParents(model), pose);
        REQUIRE(rest.has_value());
        const orosmo::renderer::Aabb restBox = an::poseBounds(parts, *rest);
        REQUIRE(restBox.valid());
        for (const glm::vec3 &p : skinnedPositions(model, pose))
        {
            CHECK(inside(restBox, p));
        }
        CHECK(restBox.min.y == doctest::Approx(0.0f));
        CHECK(restBox.max.y == doctest::Approx(1.5f));

        // Coude plié de 90 degrés et déplacé de 3 m : le haut du bras sort de la sphère au repos (rayon < 0,8 m).
        pose.nodes[2].translation = {3.0f, 0.75f, 0.0f};
        pose.nodes[2].rotation = glm::angleAxis(1.5707964f, glm::vec3(0, 0, 1));
        const auto world = an::worldMatrices(an::nodeParents(model), pose);
        REQUIRE(world.has_value());
        const orosmo::renderer::Aabb box = an::poseBounds(parts, *world);
        bool outside = false;
        for (const glm::vec3 &p : skinnedPositions(model, pose))
        {
            CHECK(inside(box, p));
            outside = outside || glm::length(p - restBox.center()) > restBox.radius() * 1.5f;
        }
        CHECK(outside);          // la pose sort bien de l'ancien cadre (sphère au repos agrandie de moitié)
        CHECK(box.max.x > 2.5f); // coude à 3 m, plié : la partie du coude va de x = 2,25 à 2,75

        // Un nœud non skinné : sa boîte posée par son nœud.
        as::Model rigid;
        as::MeshPrimitive prim;
        prim.positions = {{-1, 0, 0}, {1, 0, 0}, {0, 2, 0}};
        prim.indices = {0, 1, 2};
        rigid.meshes.push_back({"tri", {prim}});
        rigid.nodes.resize(1);
        rigid.nodes[0].mesh = 0;
        an::Pose moved = an::restPose(rigid);
        moved.nodes[0].translation = {5, 0, 0};
        const auto rigidWorld = an::worldMatrices(an::nodeParents(rigid), moved);
        REQUIRE(rigidWorld.has_value());
        const orosmo::renderer::Aabb tri = an::poseBounds(an::poseBoundsParts(rigid), *rigidWorld);
        CHECK(tri.min.x == doctest::Approx(4.0f));
        CHECK(tri.max.x == doctest::Approx(6.0f));
        CHECK(tri.max.y == doctest::Approx(2.0f));
        CHECK_FALSE(an::poseBounds(an::poseBoundsParts(as::Model{}), {}).valid());
    }

    TEST_CASE("poseBounds follows weights that do not sum to 1 (more than four influences, only the first set kept) (M10 L8, G621)")
    {
        // Ce que donne l'import d'un sommet à huit influences de 1/8 (JOINTS_1 / WEIGHTS_1 ignorés, WEIGHTS_0 gardé tel quel) : quatre
        // poids dont la somme vaut 0,5. Le skinning ne la divise pas : le sommet est rendu à mi-chemin du nœud du maillage.
        as::Model model = tests::makeArm39();
        for (orosmo::core::Vec4 &w : model.meshes[0].primitives[0].weights)
        {
            w *= 0.5f;
        }
        model.nodes[0].translation = {1.0f, 2.0f, 0.0f}; // nœud du maillage hors de l'origine : l'échelle est prise dans son repère
        const std::vector<an::PoseBoundsPart> parts = an::poseBoundsParts(model);
        REQUIRE(parts.size() == 2);
        CHECK(parts[0].minWeightSum == doctest::Approx(0.5f));
        CHECK(parts[0].maxWeightSum == doctest::Approx(0.5f));
        an::Pose pose = an::restPose(model);
        for (int bent = 0; bent < 2; ++bent)
        {
            if (bent == 1)
            {
                pose.nodes[2].translation = {3.0f, 0.75f, 0.0f};
                pose.nodes[2].rotation = glm::angleAxis(1.5707964f, glm::vec3(0, 0, 1));
            }
            const auto world = an::worldMatrices(an::nodeParents(model), pose);
            REQUIRE(world.has_value());
            const orosmo::renderer::Aabb box = an::poseBounds(parts, *world);
            REQUIRE(box.valid());
            for (const glm::vec3 &p : skinnedPositions(model, pose))
            {
                CHECK(inside(box, p));
            }
            if (bent == 0)
            {
                // Au repos, le bras va de y = 0 à 1,5 ; dans le repère du nœud du maillage (y = 2), de -2 à -0,5 ; la moitié, de -1 à
                // -0,25 : rendu de y = 1 à 1,75.
                CHECK(box.min.y == doctest::Approx(1.0f));
                CHECK(box.max.y == doctest::Approx(1.75f));
            }
        }
    }
}
