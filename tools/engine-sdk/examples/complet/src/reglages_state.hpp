// Ce que ReglagesView.cui affiche et modifie. La vue ne décide rien : curseurs, cases et boutons écrivent ici, et la scène
// (scenes/reglages.hpp) applique les changements dans `update`.
#pragma once

#include <orosmo/orosmo.hpp> // OROSMO_KEEP

#include <string>

struct ReglagesState
{
    int onglet = 0; // 0 : Son, 1 : Image, 2 : Commandes
    // Son, en % (les curseurs écrivent des nombres à virgule ; la scène les arrondit).
    double general = 100.0;
    double musique = 100.0;
    double effets = 100.0;
    // Image.
    int ombres = 2; // 0 basse, 1 moyenne, 2 haute
    bool vsync = false;
    bool compteur = true;
    std::string demande; // "retour" ou "defaut", traitée par la scène

    void retour() { demande = "retour"; }
    void parDefaut() { demande = "defaut"; }

    OROSMO_KEEP(onglet, general, musique, effets, ombres, vsync, compteur, demande) // gardés quand le code est rechargé
};
