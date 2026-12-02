// Un Service : il tourne sur son propre fil, à côté du jeu. Il ne touche jamais aux scènes ni au moteur : il lit ce qu'on
// publie (`publish` / `read`, sûrs entre fils) et connaît le nom de la scène en cours.
#pragma once

#include <orosmo/orosmo.hpp>

#include <fstream>

// Publié par la scène de collecte.
struct ScoreEnCours
{
    int score = 0;
};

struct SauvegardeAuto : oro::Service
{
    int dernier = -1;

    void start() override { setInterval(1.0f); } // `update` une fois par seconde

    void update() override { ecrire(); }
    void stop() override { ecrire(); } // une dernière fois en quittant

    void ecrire()
    {
        const int score = read<ScoreEnCours>().score;
        if (score == dernier)
            return;
        std::ofstream fichier("score_en_cours.txt");
        fichier << score << '\n';
        fichier.close();
        if (fichier)
            dernier = score; // retenu seulement s'il est écrit : sinon, nouvel essai la fois suivante
    }
};
