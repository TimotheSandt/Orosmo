// L'écran de réglages, ouvert par le bouton « Réglages » du menu : volumes, ombres, synchronisation verticale, compteur
// d'images, et la liste des commandes. La vue (ReglagesView.cui) ne fait que montrer et modifier `ReglagesState` ; la scène
// applique les changements à chaque image et les garde dans `data<Reglages>()` (sauvegarde.hpp), écrite dans reglages.txt
// au retour vers le menu.
#pragma once

#include <orosmo/orosmo.hpp>

#include "ReglagesView.gen.h" // généré à la compilation à partir de ReglagesView.cui
#include "reglages_state.hpp"
#include "sauvegarde.hpp"

#include <cmath>

struct EcranReglages : oro::Scene
{
    ReglagesState etat;
    oro::Entity signe{};
    float angle = 0.0f;
    bool focusDonne = false;
    OROSMO_KEEP(etat, signe, angle, focusDonne) // gardés quand le code est rechargé

    // Retour : Échap et Start comme partout (main.cpp), et B, le « retour » habituel d'un menu à la manette. Le même nom
    // qu'une action commune : celle de la scène la cache.
    static void actions(oro::Actions &a)
    {
        using namespace oro;
        a.add("retour", {Key::Escape, Pad::Start, Pad::B});
    }

    // Un son pour essayer le volume des effets pendant qu'on le règle : au plus un tous les dixièmes de seconde.
    static void sounds(oro::Sounds &s) { s.add("essai", "sons/rebond.ogg", {.volume = 0.6f, .cooldown = 0.1f}); }

    void start() override
    {
        using namespace oro;
        // Le décor, à droite du panneau : un sol chaud, les rochers du menu, des galets aux couleurs du thème, le cube du menu.
        plane({.size = {80.0f, 1.0f, 80.0f}, .color = {0.27f, 0.21f, 0.17f}});
        cube({.position = {0.0f, 15.0f, -16.0f}, .size = {200.0f, 40.0f, 1.0f}, .color = {0.20f, 0.16f, 0.13f}}); // le fond
        loadGroup("rochers", {.position = Vec3{4.6f, 0.0f, -3.4f}});
        sphere({.position = {3.0f, 0.55f, 0.6f}, .size = Vec3{1.1f}, .color = {0.93f, 0.60f, 0.41f}});  // terre cuite
        sphere({.position = {4.4f, 0.3f, 1.8f}, .size = Vec3{0.6f}, .color = {0.61f, 0.80f, 0.66f}});  // mousse
        sphere({.position = {6.1f, 0.7f, 0.0f}, .size = Vec3{1.4f}, .color = {0.94f, 0.91f, 0.88f}}); // crème
        sphere({.position = {5.3f, 0.2f, 2.7f}, .size = Vec3{0.4f}, .color = {0.93f, 0.60f, 0.41f}});
        signe = cube({.position = {4.6f, 2.0f, 0.3f}, .size = Vec3{0.9f}, .color = Color::orange});
        sunLight({-0.75f, -0.5f, -0.4f}, {1.0f, 0.86f, 0.70f}, 0.95f);
        ambientLight(0.32f, {0.85f, 0.82f, 0.95f});
        placeCamera({0.4f, 2.7f, 6.2f}, {1.5f, 0.9f, 0.2f});

        // Les valeurs actuelles dans l'écran.
        const Reglages &r = data<Reglages>();
        etat.general = r.general;
        etat.musique = r.musique;
        etat.effets = r.effets;
        etat.ombres = r.ombres;
        etat.vsync = r.vsync;
        etat.compteur = r.compteur;

        playMusic("sons/menu.ogg"); // pour entendre le volume de la musique pendant qu'on le règle
        showMenu(cui::ReglagesView{.state = &etat});
    }

    void update(float dt) override
    {
        using namespace oro;
        angle += 25.0f * dt;
        setRotation(signe, {25.0f, angle, 10.0f});

        // Comme un jeu à la manette : le premier réglage a le focus (et son anneau) dès l'ouverture. Par l'application
        // complète (`app()`), l'API simple n'ayant pas d'appel pour cela.
        if (!focusDonne)
        {
            if (orosmo::ui::Widget *premier = app().ui().find("general"))
            {
                app().ui().focus(premier);
                app().ui().setFocusVisible(true);
            }
            focusDonne = true;
        }

        Reglages &r = data<Reglages>();
        if (etat.demande == "defaut")
        {
            const Reglages defaut;
            etat.general = defaut.general;
            etat.musique = defaut.musique;
            etat.effets = defaut.effets;
            etat.ombres = defaut.ombres;
            etat.vsync = defaut.vsync;
            etat.compteur = defaut.compteur;
        }

        // Ce que l'écran montre devient le réglage ; les volumes s'appliquent tout de suite (le compteur aussi : il lit
        // `data<Reglages>()`), les ombres et la vsync au prochain lancement (main.cpp).
        Reglages voulu = r;
        voulu.general = static_cast<int>(std::lround(etat.general));
        voulu.musique = static_cast<int>(std::lround(etat.musique));
        voulu.effets = static_cast<int>(std::lround(etat.effets));
        voulu.ombres = etat.ombres;
        voulu.vsync = etat.vsync;
        voulu.compteur = etat.compteur;
        if (voulu.general != r.general)
            setVolume(Mix::Master, static_cast<float>(voulu.general) / 100.0f);
        if (voulu.musique != r.musique)
            setVolume(Mix::Music, static_cast<float>(voulu.musique) / 100.0f);
        if (voulu.effets != r.effets)
        {
            setVolume(Mix::Effects, static_cast<float>(voulu.effets) / 100.0f);
            playSound("essai");
        }
        r = voulu;

        if (etat.demande == "retour" || pressed("retour"))
        {
            r.enregistrer();
            changeScene("menu");
        }
        etat.demande.clear();
    }
};
