// Un petit jeu complet : ramasser les pièces avant la fin du temps.
#pragma once

#include <orosmo/orosmo.hpp>

#include "HudView.gen.h"
#include "hud_state.hpp"
#include "sauvegarde.hpp"
#include "sauvegarde_auto.hpp"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

struct Collecte : oro::Scene
{
    static constexpr float kVitesse = 6.0f; // mètres par seconde
    static constexpr float kDuree = 30.0f;  // secondes

    HudState hud;
    oro::Entity joueur{};
    oro::Entity lampe{};
    std::vector<oro::Entity> pieces;
    float temps = kDuree;
    int score = 0;
    int posees = 0; // pour placer la pièce suivante
    float fin = -1.0f; // secondes depuis la fin de la partie ; négatif : on joue
    bool partir = false; // le départ vers le menu est demandé
    oro::Entity trophee{}; // à 10 pièces : un rocher, lu en arrière-plan
    oro::Job lecture;      // sa lecture en cours ; non gardée : un rechargement l'annule, `update` la redemande
    OROSMO_KEEP(hud, joueur, lampe, pieces, temps, score, posees, fin, partir, trophee) // gardés quand le code est rechargé

    static void actions(oro::Actions &a)
    {
        using namespace oro;
        // Un axe vaut de -1 à 1 ; plusieurs façons de le dire peuvent être données au même nom.
        a.axis("gauche-droite", Stick::LeftX);
        a.axis("gauche-droite", Key::Left, Key::Right);
        a.axis("gauche-droite", Key::A, Key::D);
        a.axis("avant-arriere", Stick::LeftY); // positif vers nous
        a.axis("avant-arriere", Key::Up, Key::Down);
        a.axis("avant-arriere", Key::W, Key::S);
        a.add("piece", {Mouse::Left, Pad::X});
    }

    void start() override
    {
        using namespace oro;
        joueur = cube({.position = {0.0f, 0.5f, 0.0f}, .color = Color::blue});
        plane({.size = {16.0f, 1.0f, 16.0f}, .color = Color::grey});
        sunLight({-0.4f, -0.9f, -0.3f}, Color::white, 0.6f);
        ambientLight(0.25f);
        lampe = pointLight({0.0f, 2.0f, 0.0f}, Color::yellow, 1.5f, 6.0f); // suit le joueur

        for (int i = 0; i < 6; ++i)
            poserPiece();

        hud.titre = "La collecte";
        hud.aide = "Flèches / stick : bouger  Clic : pièce  Échap : menu";
        showView(cui::HudView{.state = &hud});
    }

    // Les mouvements dans la physique : même vitesse sur toutes les machines.
    void fixedUpdate(float dt) override
    {
        using namespace oro;
        if (fin >= 0.0f) // la partie est finie : on ne bouge plus
            return;
        const float x = value("gauche-droite");
        const float z = value("avant-arriere");

        Position &p = position(joueur); // à ne pas garder : créer ou détruire un objet la déplace
        p.x = std::clamp(p.x + x * kVitesse * dt, -7.5, 7.5);
        p.z = std::clamp(p.z + z * kVitesse * dt, -7.5, 7.5);
    }

    void update(float dt) override
    {
        using namespace oro;
        const Position moi = positionOf(joueur); // positionOf : une copie, sans marquer l'objet comme déplacé

        // Ramasser : détruire les pièces assez proches.
        for (std::size_t i = pieces.size(); i-- > 0;)
        {
            const Position piece = positionOf(pieces[i]);
            const double dx = piece.x - moi.x;
            const double dz = piece.z - moi.z;
            if (dx * dx + dz * dz < 0.8 * 0.8)
            {
                destroy(pieces[i]);
                pieces.erase(pieces.begin() + static_cast<std::ptrdiff_t>(i));
                ++score;
                poserPiece();
            }
        }

        if (pressed("piece"))
            poserPiece();

        // Le trophée : lu sur un fil (`Loader`, sans le moteur), fait ici à son arrivée, une image plus tard au moins ; la partie
        // ne s'arrête pas pendant la lecture. Une lecture annulée (rechargement du code) est `done()` : redemandée.
        if (score >= 10 && trophee.isNull() && lecture.done())
            lecture = background([](Loader &load) { return load.object("props/rocher"); }).then([this](Loaded rocher) {
                trophee = object(rocher, {.position = {0.0f, 0.3f, -6.5f}, .scale = Vec3{0.8f}});
            });

        // La caméra et la lampe suivent le joueur.
        const Vec3 ici{static_cast<float>(moi.x), static_cast<float>(moi.y), static_cast<float>(moi.z)};
        placeCamera(ici + Vec3{0.0f, 9.0f, 8.0f}, ici);
        setPosition(lampe, {moi.x, 2.0, moi.z});

        publish(ScoreEnCours{score}); // lu par le service de sauvegarde, sur son fil

        if (pressed("retour")) // Échap : le menu se prépare, la partie continue un instant, puis on y va
            changeSceneWhenReady("menu");
        if (fin < 0.0f)
        {
            temps -= dt;
            hud.ligne = "Score : " + std::to_string(score) + "    Temps : " + std::to_string(static_cast<int>(temps) + 1);
            if (temps <= 0.0f)
            {
                // Fin de partie, « comme une porte qui s'ouvre » : on demande le menu tout de suite, il se prépare pendant
                // la petite animation de fin, et c'est la scène qui choisit quand partir.
                fin = 0.0f;
                prepareScene("menu");
                hud.ligne = "Temps écoulé ! Score : " + std::to_string(score);
            }
            return;
        }
        fin += dt; // l'animation de fin : le joueur s'élève en tournant
        setPosition(joueur, {moi.x, 0.5 + 1.5 * static_cast<double>(fin), moi.z});
        setRotation(joueur, {0.0f, 360.0f * fin, 0.0f});
        if (fin >= 2.0f && !partir)
        {
            partir = true;
            changeSceneWhenReady("menu"); // prêt : à l'image suivante ; sinon, dès qu'il l'est
        }
    }

    // Une scène préparée par `prepareScene` est prête (ici, le menu) : appelé une fois. `sceneReady("menu")` le dit aussi.
    void onSceneReady(std::string_view scene) override
    {
        if (scene == "menu")
            hud.aide = "Retour au menu...";
    }

    // Une fois, en quittant la scène (changement de scène ou fin du jeu).
    void stop() override
    {
        Sauvegarde &sauvegarde = data<Sauvegarde>();
        sauvegarde.dernier = score;
        if (score > sauvegarde.record)
        {
            sauvegarde.record = score;
            sauvegarde.aEnregistrer = true;
        }
        if (sauvegarde.aEnregistrer) // réessayé à la partie suivante tant que l'écriture échoue
            sauvegarde.aEnregistrer = !sauvegarde.enregistrer();
    }

    // Une fonction à vous, comme dans n'importe quelle classe.
    void poserPiece()
    {
        // Positions régulières mais dispersées, sans hasard.
        const float x = static_cast<float>((posees * 7) % 13) - 6.0f;
        const float z = static_cast<float>((posees * 5) % 11) - 5.0f;
        ++posees;
        pieces.push_back(sphere({.position = {x, 0.4f, z}, .size = {0.6f, 0.6f, 0.6f}, .color = oro::Color::random()}));
    }
};
