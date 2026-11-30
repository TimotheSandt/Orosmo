// Ce que HudView.cui affiche pendant le jeu : la scène écrit dans ces champs, l'écran suit.
#pragma once

#include <string>

struct HudState
{
    std::string titre;
    std::string ligne;
    std::string aide;
};
