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
    OROSMO_KEEP(etat, decor, angle) // gardés quand le code est rechargé

    // Ce que le menu lit : préparé par les scènes qui y reviennent (`changeSceneWhenReady("menu")`, collecte.hpp).
    static void preload(oro::Preload &p)
    {
        p.group("rochers");
        p.sound("sons/menu.ogg");
    }

    // Une fois, à l'entrée dans la scène. (Pas dans le constructeur : le moteur n'y est pas encore relié.)
    void start() override
    {
        using namespace oro;
        // La scène de la balle se prépare dès maintenant, pendant que le menu tourne : ses fichiers (déclarés par
        // `Balle::preload`) sont lus sur un autre fil, ses modèles et textures faits peu à peu. Quand on clique, elle démarre
        // sans figer ; si on clique avant la fin, l'écran de chargement (scenes/chargement.hpp) la montre se finir.
        prepareScene("balle");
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
        using namespace oro;
        angle += 40.0f * dt;
        setRotation(decor, {20.0f, angle, 0.0f}); // degrés

        // Où en est la préparation : la barre et le texte de la vue ne font que l'afficher.
        const SceneProgress balle = sceneProgress("balle");
        etat.avancement = balle.fraction;
        if (balle.ready())
            etat.preparation = "La balle est prête";
        else if (balle.state == PrepareState::Failed)
            etat.preparation = "Préparation impossible : " + balle.error;
        else if (balle.state == PrepareState::Preparing)
            etat.preparation = "Préparation de la balle : " + std::to_string(static_cast<int>(balle.fraction * 100.0f)) + " %" +
                               (balle.current.empty() ? std::string() : " (" + balle.current + ")");

        if (etat.demande == "quitter" || started("retour")) // Échap : action commune
            quit();
        else if (!etat.demande.empty())
            changeScene(etat.demande); // prend effet à l'image suivante
        etat.demande.clear();
    }
};
