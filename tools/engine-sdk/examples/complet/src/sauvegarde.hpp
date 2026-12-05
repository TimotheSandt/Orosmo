// Ce qui survit aux changements de scène. Une structure ordinaire : le moteur en garde une, `data<Sauvegarde>()` la rend.
// Pour la garder entre deux lancements, c'est du C++ normal (un fichier texte).
#pragma once

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <string>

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

// Les réglages du joueur, changés par l'écran « Réglages » (scenes/reglages.hpp) et gardés dans reglages.txt (une ligne
// « nom valeur » par réglage). `main` les lit avant d'ouvrir la fenêtre : les ombres et la synchronisation verticale sont
// choisies à l'ouverture, un changement vaut donc pour le lancement suivant ; les volumes et le compteur changent tout de suite.
struct Reglages
{
    int general = 100; // volumes en % (0 à 100) : tous les sons, la musique, les effets
    int musique = 100;
    int effets = 100;
    int ombres = 2;       // qualité : 0 basse, 1 moyenne, 2 haute (ShadowQuality::Low, Medium, High)
    bool vsync = false;   // synchronisation verticale
    bool compteur = true; // le compteur d'images, en haut à droite (compteur.hpp)

    void charger()
    {
        std::ifstream fichier("reglages.txt");
        std::string nom;
        int valeur = 0;
        while (fichier >> nom >> valeur)
        {
            if (nom == "general")
                general = std::clamp(valeur, 0, 100);
            else if (nom == "musique")
                musique = std::clamp(valeur, 0, 100);
            else if (nom == "effets")
                effets = std::clamp(valeur, 0, 100);
            else if (nom == "ombres")
                ombres = std::clamp(valeur, 0, 2);
            else if (nom == "vsync")
                vsync = valeur != 0;
            else if (nom == "compteur")
                compteur = valeur != 0;
        }
    }

    // Faux (et un message) si le fichier n'a pas pu être écrit.
    bool enregistrer() const
    {
        std::ofstream fichier("reglages.txt");
        fichier << "general " << general << "\nmusique " << musique << "\neffets " << effets << "\nombres " << ombres
                << "\nvsync " << vsync << "\ncompteur " << compteur << '\n';
        fichier.close();
        if (!fichier)
        {
            std::fputs("reglages.txt : les réglages n'ont pas pu être enregistrés\n", stderr);
            return false;
        }
        return true;
    }

    friend bool operator==(const Reglages &, const Reglages &) = default;
};
