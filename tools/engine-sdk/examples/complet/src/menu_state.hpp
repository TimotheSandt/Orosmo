// Ce que MenuView.cui affiche et appelle. L'interface ne décide rien : un bouton appelle une fonction qui note la demande,
// et la scène la traite dans `update`.
#pragma once

#include <orosmo/orosmo.hpp> // OROSMO_KEEP

#include <string>

struct MenuState
{
    std::string record = "Record : 0";
    std::string demande; // nom de la scène demandée par un bouton ; "quitter" pour sortir
    // Préparation de la scène de la balle, lancée à l'ouverture du menu (écrites par la scène à chaque image, lues par la vue).
    double avancement = 0.0; // 0 à 1
    std::string preparation = "Préparation de la balle...";

    void jouerBalle() { demande = "balle"; }
    void jouerCollecte() { demande = "collecte"; }
    void reglages() { demande = "reglages"; } // l'écran de réglages (scenes/reglages.hpp)
    void quitter() { demande = "quitter"; }

    OROSMO_KEEP(record, demande, avancement, preparation) // gardés avec la scène quand son code est rechargé
};
