// Ce que FpsView.cui affiche.
#pragma once

#include <orosmo/orosmo.hpp> // OROSMO_KEEP

#include <string>

struct FpsState
{
    std::string images;
    std::string details;
    std::string physique;
    std::string temps;
    std::string scene; // la scène en cours et ses objets
    std::string dessins; // appels de dessin de la dernière image

    OROSMO_KEEP(images, details, physique, temps, scene, dessins) // gardés avec la scène quand son code est rechargé
};
