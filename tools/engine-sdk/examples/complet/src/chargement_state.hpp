// Ce que ChargementView.cui affiche : la scène de chargement écrit dans ces champs à chaque image, l'écran suit.
#pragma once

#include <string>

struct ChargementState
{
    std::string titre = "Chargement";
    double avancement = 0.0; // 0 à 1
    std::string detail;      // ce qui se prépare en ce moment
};
