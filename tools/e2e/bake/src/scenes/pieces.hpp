// Deux pièces fixes à éclairage précalculé (grille de sondes, soleil Baked, une lampe Mixed), un atelier aux lightmaps (M10 L7c-7,
// avec un modèle glTF depuis M10 L7c-8) et un menu sans éclairage cuit.
#pragma once

#include <orosmo/assets/model.hpp>
#include <orosmo/orosmo.hpp>

#include <cmath>
#include <cstdint>
#include <utility>

// M10 L7c-8 : une caisse en modèle glTF, faite par le code (un pavé fermé de 24 sommets, normales par face, sans second jeu d'UV :
// `ModelDesc::generateLightmapUvs` les lui donne). Un vrai jeu lirait un fichier : `model("caisse.glb", {...})`.
inline orosmo::assets::Model caisse(float half)
{
    namespace as = orosmo::assets;
    as::MeshPrimitive p;
    const oro::Vec3 normals[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    const float corners[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
    for (const oro::Vec3 &n : normals)
    {
        const oro::Vec3 u = std::abs(n.y) > 0.5f ? oro::Vec3{1.0f, 0.0f, 0.0f} : oro::Vec3{0.0f, 1.0f, 0.0f};
        const oro::Vec3 v{n.y * u.z - n.z * u.y, n.z * u.x - n.x * u.z, n.x * u.y - n.y * u.x};
        const auto base = static_cast<std::uint32_t>(p.positions.size());
        for (const auto &corner : corners)
        {
            p.positions.push_back((n + u * corner[0] + v * corner[1]) * half);
            p.normals.push_back(n);
        }
        for (const std::uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u})
            p.indices.push_back(base + i);
    }
    p.material = 0;
    p.boundsMin = oro::Vec3{-half};
    p.boundsMax = oro::Vec3{half};
    as::Model m;
    as::MeshData mesh;
    mesh.name = "caisse";
    mesh.primitives.push_back(std::move(p));
    m.meshes.push_back(std::move(mesh));
    as::MaterialData bois;
    bois.name = "bois";
    bois.baseColorFactor = {0.75f, 0.6f, 0.35f, 1.0f};
    bois.metallicFactor = 0.0f;
    bois.roughnessFactor = 1.0f;
    m.materials.push_back(bois);
    as::NodeData node;
    node.name = "caisse";
    node.mesh = 0;
    m.nodes.push_back(node);
    as::SceneData scene;
    scene.roots = {0};
    m.scenes.push_back(scene);
    m.defaultScene = 0;
    return m;
}

struct Menu : oro::Scene
{
    void start() override
    {
        using namespace oro;
        plane({.size = {4.0f, 1.0f, 4.0f}, .color = Color::grey});
        sunLight({-0.5f, -1.0f, -0.3f});
        placeCamera({0.0f, 2.0f, 4.0f}, {0.0f, 0.0f, 0.0f});
    }
};

struct Salle : oro::Scene
{
    void start() override
    {
        using namespace oro;
        plane({.size = {8.0f, 1.0f, 8.0f}, .color = Color::white});
        cube({.position = {-1.5f, 1.5f, 0.0f}, .size = {0.6f, 3.0f, 6.0f}, .color = Color::red});
        sunLight({-0.6f, -1.0f, -0.2f}).setLightMode(LightMode::Baked);
        ambientLight(0.2f);
        placeCamera({1.5f, 2.0f, 3.0f}, {-0.6f, 0.3f, 0.0f});
        irradianceVolume({-3.0f, 0.0f, -3.0f}, {3.0f, 3.0f, 3.0f}, 1.5f);
        bakedLighting("lighting/salle.oglight");
    }
};

struct Couloir : oro::Scene
{
    void start() override
    {
        using namespace oro;
        plane({.size = {3.0f, 1.0f, 10.0f}, .color = Color::white});
        cube({.position = {1.2f, 1.0f, 0.0f}, .size = {0.4f, 2.0f, 10.0f}, .color = Color::blue});
        sunLight({0.4f, -1.0f, 0.1f}).setLightMode(LightMode::Mixed);
        ambientLight(0.2f);
        placeCamera({-1.0f, 1.6f, 4.0f}, {0.5f, 0.6f, 0.0f});
        irradianceVolume({-1.5f, 0.0f, -5.0f}, {1.5f, 2.0f, 5.0f}, 1.0f);
        reflectionProbe({0.0f, 1.0f, 0.0f}, {3.0f, 2.0f, 10.0f});
        bakedLighting("lighting/couloir.oglight");
    }
};

// M10 L7c-7 : un atelier aux lightmaps : le sol, le mur et l'établi contribuent (`setContributeGI`) ; soleil Baked ; ni grille ni
// sonde de reflet : le fichier n'a que les lightmaps (OGBL v2, sections LMPG, LMOB, SCNH).
// M10 L7c-8 : et une caisse, un MODÈLE glTF qui contribue aussi (ses UV2 sont générées à la lecture) : quatre objets cuits.
struct Atelier : oro::Scene
{
    void start() override
    {
        using namespace oro;
        plane({.size = {6.0f, 1.0f, 6.0f}, .color = Color::white}).setContributeGI();
        cube({.position = {-1.2f, 1.0f, 0.0f}, .size = {0.4f, 2.0f, 5.0f}, .color = Color::orange}).setContributeGI();
        cube({.position = {0.6f, 0.4f, 0.3f}, .size = {1.2f, 0.8f, 0.8f}, .color = Color::blue}).setContributeGI();
        model(caisse(0.35f), {.position = {0.2f, 0.35f, 1.6f}, .generateLightmapUvs = true}).setContributeGI();
        sunLight({0.5f, -1.0f, -0.3f}).setLightMode(LightMode::Baked);
        ambientLight(0.15f);
        placeCamera({2.0f, 3.0f, 3.5f}, {-0.2f, 0.3f, 0.0f});
        lightmapResolution(8.0f);
        bakedLighting("lighting/atelier.oglight");
    }
};
