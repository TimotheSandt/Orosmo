// Un Monitor : il tourne après la scène, à chaque image, du début à la fin du jeu. Il voit la scène en cours et son
// interface passe par-dessus. (Un traitement long irait plutôt dans un Service : le Monitor retient l'image.)
#pragma once

#include <orosmo/orosmo.hpp>

#include "FpsView.gen.h"
#include "fps_state.hpp"

#include <format>

struct Compteur : oro::Monitor
{
    FpsState etat;

    void start() override { showView(cui::FpsView{.state = &etat}); }

    void update(float) override
    {
        const oro::FrameStats s = frameStats(); // mesuré par le moteur
        etat.images = std::format("{:.0f} images/s  ({:.2f} ms)", s.average, s.milliseconds);
        etat.details = std::format("min {:.0f}  max {:.0f}  1 % lent {:.0f}", s.min, s.max, s.low1);
        // La scène en cours et ce qu'elle contient : `objects()` donne chaque objet (genre, nom, position, groupe, fichier).
        // F12 ouvre les outils de debug du moteur (console, entités et leurs composants, profileur) : en debug seulement.
        if (const oro::Scene *scene = currentScene())
            etat.scene = std::format("scène {} : {} objets", sceneName(), scene->objectCount());
        else
            etat.scene = "pas de scène";
    }
};
