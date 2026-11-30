// Ce qui survit aux changements de scène. Une structure ordinaire : le moteur en garde une, `data<Sauvegarde>()` la rend.
// Pour la garder entre deux lancements, c'est du C++ normal (un fichier texte).
#pragma once

#include <cstdio>
#include <fstream>

struct Sauvegarde
{
    int record = 0;      // meilleur score de la collecte
    int dernier = 0;     // score de la dernière partie

    void charger()
    {
        std::ifstream fichier("record.txt");
        if (fichier)
            fichier >> record;
    }

    void enregistrer() const
    {
        std::ofstream fichier("record.txt");
        if (!(fichier << record << '\n') || !fichier.flush())
            std::fputs("record.txt : le record n'a pas pu être enregistré\n", stderr);
    }
};
