// Le menu principal.
#pragma once

#include <orosmo/orosmo.hpp>

#include "MenuView.gen.h" // généré à la compilation à partir de MenuView.cui
#include "menu_state.hpp"
#include "sauvegarde.hpp"

#include <string>

struct Menu : oro::Scene
{
    MenuState etat;
    oro::Entity decor{};
    float angle = 0.0f;

    // Une fois, à l'entrée dans la scène. (Pas dans le constructeur : le moteur n'y est pas encore relié.)
    void start() override
    {
        using namespace oro;
        decor = cube(
            {
                .position = {-3.0f, 0.0f, 0.0f}, 
                .size = {1.5f, 1.5f, 1.5f}, 
                .color = Color::orange
            });
        // Un groupe décrit par un fichier (assets/rochers.group.json) : ses objets, leurs maillages, textures, niveaux de détail
        // et ombres viennent des fichiers. Le code ne donne que l'emplacement, qui l'emporte sur celui écrit dans le fichier.
        loadGroup("rochers", {.position = Vec3{3.0f, -0.8f, -1.0f}});
        sunLight({-0.6f, -0.8f, -0.5f});
        ambientLight(0.35f);
        placeCamera({0.0f, 1.5f, 6.0f}, {0.0f, 0.0f, 0.0f});

        etat.record = "Record : " + std::to_string(data<Sauvegarde>().record);
        playMusic("sons/menu.ogg"); // en boucle ; arrêtée toute seule quand on change de scène (res/sons/LICENCES.md)
        showMenu(cui::MenuView{.state = &etat}); // showMenu : la manette se déplace entre les boutons
    }

    // Une fois par image. `dt` : secondes écoulées depuis l'image précédente.
    void update(float dt) override
    {
        angle += 40.0f * dt;
        setRotation(decor, {20.0f, angle, 0.0f}); // degrés

        if (etat.demande == "quitter" || started("retour")) // Échap : action commune
            quit();
        else if (!etat.demande.empty())
            changeScene(etat.demande); // prend effet à l'image suivante
        etat.demande.clear();
    }
};
