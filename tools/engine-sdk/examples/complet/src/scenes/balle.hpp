// La physique à rythme fixe : `fixedUpdate` ne dépend pas de la vitesse de l'écran.
// Le moteur n'a pas de moteur physique : gravité et rebonds sont écrits ici.
#pragma once

#include <orosmo/orosmo.hpp>

#include "HudView.gen.h"
#include "hud_state.hpp"

#include <algorithm>
#include <atomic>
#include <string>
#include <vector>

struct Balle : oro::Scene
{
    HudState hud;
    std::vector<oro::Entity> balles{};
    std::vector<float> vitesseY {}; // vitesse verticale de chaque balle
    std::vector<char> choc {}; // 1 : cette balle vient de rebondir (le son se joue dans `update`)
    std::atomic<int> rebonds{0}; // compté par plusieurs fils pendant la physique
    std::atomic<int> secondes{0}; // écrit par un autre fil : atomique

    // Les actions de la scène : ce que le joueur veut faire, à part des touches qui le disent.
    static void actions(oro::Actions &a)
    {
        using namespace oro;
        a.add("sauter", {Key::Space, Pad::A});
        a.add("caisse", {Key::C, Pad::X});
        a.add("ajouter", {Key::Enter, Pad::Y});
    }

    void start() override
    {
        using namespace oro;
        setPhysicsRate(240); // cette scène seulement

        balles.push_back(sphere({.position = {0.0f, 4.0f, 0.0f}, .color = Color::orange}));
        vitesseY.push_back(0.0f);
        choc.push_back(0);
        const Entity sol = plane({.size = {12.0f, 1.0f, 12.0f}, .color = Color::green});
        const Entity bleue = cube({.position = {-3.0f, 0.5f, -2.0f}, .color = Color::blue});
        const Entity violette = cube({.position = {3.0f, 0.75f, -1.0f}, .size = {1.0f, 1.5f, 1.0f}, .color = Color::purple});

        // Ombres en cache : celles du décor fixe sont dessinées une fois et gardées, seules les balles sont redessinées.
        setStatic(sol);
        setStatic(bleue);
        setStatic(violette);
        const Entity soleil = sunLight({-0.5f, -0.8f, -0.4f});
        setShadowCached(soleil);
        setShadowResolution(soleil, 2048); // cette lumière seulement
        ambientLight(0.3f);
        placeCamera({0.0f, 3.5f, 9.0f}, {0.0f, 1.5f, 0.0f});

        hud.titre = "La balle";
        hud.aide = "Espace : relancer  Entrée : balle  C : caisse  Échap : menu";
        // Un fil propre à la scène : répété ici toutes les secondes, arrêté tout seul quand on quitte la scène.
        every(1.0f, [this] { ++secondes; });
        showView(cui::HudView{.state = &hud}); // showView : un affichage, la manette reste au jeu
    }


    // La physique : toujours le même `dt` (ici 1/240 s). `parallelFor` répartit les balles entre plusieurs fils : chacun
    // ne touche qu'à SA balle, rien n'est créé ni détruit pendant ce temps, et le compteur partagé est atomique.
    void fixedUpdate(float dt) override
    {
        parallelFor(balles.size(), [&](std::size_t i) {
            vitesseY[i] -= 9.81f * dt;
            oro::Position &p = position(balles[i]);
            p.y += vitesseY[i] * dt;
            if (p.y < 0.5)
            {
                p.y = 0.5;
                if (vitesseY[i] < -1.0f)
                {
                    ++rebonds;
                    choc[i] = 1; // un son ne se joue pas depuis ce fil : on le note, `update` le jouera
                }
                vitesseY[i] = -vitesseY[i] * 0.8f; // le rebond perd de l'énergie
            }
        });
    }

    // L'affichage et les commandes.
    void update(float) override // `dt` non nommé : il ne sert pas ici
    {
        using namespace oro;
        if (started("sauter")) // started : une seule fois par appui
            std::fill(vitesseY.begin(), vitesseY.end(), 6.0f);
        for (std::size_t i = 0; i < choc.size(); ++i) // le son du rebond, à l'endroit de la balle (res/sons/LICENCES.md)
            if (choc[i])
            {
                choc[i] = 0;
                playSoundAt("sons/rebond.ogg", positionOf(balles[i]), {.volume = 0.6f});
            }
        if (started("retour")) // action commune, déclarée dans main
            changeScene("menu");
        if (started("caisse")) // une caisse de couleur au hasard
            cube({.position = {static_cast<float>(secondes % 7) - 3.0f, 0.5f, 2.0f}, .color = Color::random()});
        if (started("ajouter")) { // Ajouter une balle
            balles.push_back(sphere({.position = {0.0f, 4.0f, 0.0f}, .color = Color::random()}));
            vitesseY.push_back(0.0f);
            choc.push_back(0);
        }
        hud.ligne = "Rebonds : " + std::to_string(rebonds.load()) + 
                "    Temps : " + std::to_string(secondes.load()) + " s"
                "    Balle(s) : " + std::to_string(balles.size());
    }
};
