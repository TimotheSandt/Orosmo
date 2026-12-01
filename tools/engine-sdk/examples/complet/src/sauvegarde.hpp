// Ce qui survit aux changements de scène. Une structure ordinaire : le moteur en garde une, `data<Sauvegarde>()` la rend.
// Pour la garder entre deux lancements, c'est du C++ normal (un fichier texte).
#pragma once

#include <cstdio>
#include <fstream>

struct Sauvegarde
{
    int record = 0;      // meilleur score de la collecte
    int dernier = 0;     // score de la dernière partie
    bool aEnregistrer = false; // le record n'est pas encore sur le disque

    void charger()
    {
        std::ifstream fichier("record.txt");
        if (fichier)
            fichier >> record;
    }

    // Faux (et un message) si le fichier n'a pas pu être écrit.
    bool enregistrer() const
    {
        std::ofstream fichier("record.txt");
        fichier << record << '\n';
        fichier.close(); // positionne l'échec si l'écriture ou la fermeture a échoué
        if (!fichier)
        {
            std::fputs("record.txt : le record n'a pas pu être enregistré\n", stderr);
            return false;
        }
        return true;
    }
};
