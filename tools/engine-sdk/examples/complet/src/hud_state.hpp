// Ce que HudView.cui affiche pendant le jeu : la scène écrit dans ces champs, l'écran suit.
#pragma once

#include <orosmo/orosmo.hpp> // OROSMO_KEEP

#include <string>

struct HudState
{
    std::string titre;
    std::string ligne;
    std::string aide;

    OROSMO_KEEP(titre, ligne, aide) // gardés avec la scène quand son code est rechargé
};
