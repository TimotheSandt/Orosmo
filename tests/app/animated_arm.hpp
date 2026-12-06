// API-39 : un bras de deux os, deux clips d'une seconde (« bend », « twist ») : un modèle animé construit par le programme, pour
// les tests de l'API simple (tests/app/simple_animation_tests.cpp, simple_reload_tests.cpp).
#pragma once

#include <orosmo/assets/model.hpp>
#include <orosmo/core/math.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <cstdint>
#include <utility>

namespace tests
{

inline constexpr float kBendAngle = 1.5f;  // « bend » : le coude (nœud 2) tourne de 0 à 1,5 rad autour de Z en 1 s
inline constexpr float kTwistAngle = 1.0f; // « twist » : l'épaule (nœud 1) tourne de 0 à 1 rad autour de Y en 1 s

inline orosmo::assets::AnimationData clip39(const char *name, int node, orosmo::core::Vec3 axis, float angle)
{
    namespace as = orosmo::assets;
    as::AnimationData anim;
    anim.name = name;
    anim.duration = 1.0f;
    as::AnimationChannel channel;
    channel.node = node;
    channel.path = as::AnimationPath::kRotation;
    channel.interpolation = as::Interpolation::kLinear;
    channel.componentCount = 4;
    for (int i = 0; i <= 4; ++i)
    {
        const float t = static_cast<float>(i) / 4.0f;
        const glm::quat q = glm::angleAxis(angle * t, axis);
        channel.times.push_back(t);
        channel.values.insert(channel.values.end(), {q.x, q.y, q.z, q.w});
    }
    anim.channels.push_back(std::move(channel));
    return anim;
}

// Un bras de deux os, deux clips d'une seconde (« bend », « twist ») : un modèle animé construit par le programme.
inline orosmo::assets::Model makeArm39()
{
    namespace as = orosmo::assets;
    using orosmo::core::Vec3;
    as::Model m;
    as::MeshPrimitive prim;
    for (int y = 0; y <= 3; ++y)
        for (int x = 0; x <= 1; ++x)
        {
            prim.positions.emplace_back(static_cast<float>(x) * 0.5f - 0.25f, static_cast<float>(y) * 0.5f, 0.0f);
            prim.normals.emplace_back(0.0f, 0.0f, 1.0f);
            prim.uv0.emplace_back(static_cast<float>(x), static_cast<float>(y) / 3.0f);
            const float w = y <= 1 ? 0.0f : (y == 2 ? 0.5f : 1.0f);
            prim.joints.emplace_back(0, 1, 0, 0);
            prim.weights.emplace_back(1.0f - w, w, 0.0f, 0.0f);
        }
    for (std::uint32_t s = 0; s < 3; ++s)
    {
        const std::uint32_t a = s * 2;
        prim.indices.insert(prim.indices.end(), {a, a + 1, a + 3, a, a + 3, a + 2});
    }
    prim.material = 0;
    m.meshes.push_back({"arm", {prim}});
    m.materials.push_back({});
    m.materials.back().doubleSided = true;
    m.nodes.resize(3);
    m.nodes[0].name = "mesh";
    m.nodes[0].mesh = 0;
    m.nodes[0].skin = 0;
    m.nodes[1].name = "shoulder";
    m.nodes[1].children = {2};
    m.nodes[2].name = "elbow";
    m.nodes[2].parent = 1;
    m.nodes[2].translation = Vec3(0.0f, 0.75f, 0.0f);
    as::SkinData skin;
    skin.joints = {1, 2};
    skin.inverseBindMatrices = {orosmo::core::Mat4(1.0f), glm::translate(orosmo::core::Mat4(1.0f), Vec3(0.0f, -0.75f, 0.0f))};
    m.skins.push_back(skin);
    m.animations.push_back(clip39("bend", 2, Vec3(0, 0, 1), kBendAngle));
    m.animations.push_back(clip39("twist", 1, Vec3(0, 1, 0), kTwistAngle));
    m.scenes.push_back({"s", {0, 1}});
    m.defaultScene = 0;
    return m;
}

} // namespace tests
