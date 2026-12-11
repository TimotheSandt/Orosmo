// Deux pièces fixes à éclairage précalculé (grille de sondes, soleil Baked, une lampe Mixed), un atelier aux lightmaps (M10 L7c-7)
// et un menu sans éclairage cuit.
#pragma once

#include <orosmo/orosmo.hpp>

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
struct Atelier : oro::Scene
{
    void start() override
    {
        using namespace oro;
        plane({.size = {6.0f, 1.0f, 6.0f}, .color = Color::white}).setContributeGI();
        cube({.position = {-1.2f, 1.0f, 0.0f}, .size = {0.4f, 2.0f, 5.0f}, .color = Color::orange}).setContributeGI();
        cube({.position = {0.6f, 0.4f, 0.3f}, .size = {1.2f, 0.8f, 0.8f}, .color = Color::blue}).setContributeGI();
        sunLight({0.5f, -1.0f, -0.3f}).setLightMode(LightMode::Baked);
        ambientLight(0.15f);
        placeCamera({2.0f, 3.0f, 3.5f}, {-0.2f, 0.3f, 0.0f});
        lightmapResolution(8.0f);
        bakedLighting("lighting/atelier.oglight");
    }
};
