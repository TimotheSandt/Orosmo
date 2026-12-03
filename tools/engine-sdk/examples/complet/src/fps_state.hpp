// Ce que FpsView.cui affiche.
#pragma once

#include <string>

struct FpsState
{
    std::string images;
    std::string details;
    std::string physique;
    std::string temps;
    std::string scene; // la scène en cours et ses objets
    std::string dessins; // appels de dessin de la dernière image
};
