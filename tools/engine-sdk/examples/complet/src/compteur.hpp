// Un Monitor : il tourne après la scène, à chaque image, du début à la fin du jeu. Il voit la scène en cours et son
// interface passe par-dessus. (Un traitement long irait plutôt dans un Service : le Monitor retient l'image.)
#pragma once

#include <orosmo/orosmo.hpp>

#include "FpsView.gen.h"
#include "fps_state.hpp"
#include "sauvegarde.hpp"

#include <format>

struct Compteur : oro::Monitor
{
    FpsState etat;
    bool affiche = false;
    OROSMO_KEEP(etat, affiche)

    void update(float) override
    {
        // Montré ou caché selon le réglage du joueur (écran « Réglages », sauvegarde.hpp), relu à chaque image.
        if (data<Reglages>().compteur != affiche)
        {
            affiche = !affiche;
            if (affiche)
                showView(cui::FpsView{.state = &etat});
            else
                hideView();
        }
        const oro::FrameStats s = frameStats(); // mesuré par le moteur
        etat.images = std::format("{:.0f} images/s  ({:.2f} ms)", s.average, s.milliseconds);
        etat.details = std::format("min {:.0f}  max {:.0f}  1 % lent {:.0f}", s.min, s.max, s.low1);
        // La physique suit-elle ? Moins de pas par seconde que demandé, ou des pas abandonnés : c'est elle qui ralentit.
        // Sinon, comparer `update` et l'affichage (l'attente de l'écran, avec vsync, y est comptée).
        const oro::PhysicsStats p = physicsStats();
        etat.physique = std::format("physique : {:.0f}/{} pas/s, {:.2f} ms/pas (max {:.2f}), {} abandonné(s)", p.stepsPerSecond,
                                    p.rate, p.stepMilliseconds, p.stepMaxMilliseconds, p.droppedSteps);
        etat.temps = std::format("par image : physique {:.2f} ms, update {:.2f} ms, affichage {:.2f} ms", p.physicsMilliseconds,
                                 s.updateMilliseconds, s.drawMilliseconds);
        // La scène en cours et ce qu'elle contient : `objects()` donne chaque objet (genre, nom, position, groupe, fichier).
        // F12 ouvre les outils de debug du moteur (console, entités et leurs composants, profileur) : en debug seulement.
        // Ce que coûte l'image : chaque forme d'un même genre (cubes, sphères, plans) est dessinée avec les autres en UN appel,
        // son ombre aussi ; un modèle compte un appel par maillage. Les ombres ne sont redessinées que si quelque chose a bougé.
        etat.dessins = std::format("dessin : {} appels ({} objets instanciés), ombres : {} appels", s.drawCalls, s.instances,
                                   s.shadowDrawCalls);
        if (const oro::Scene *scene = currentScene())
            etat.scene = std::format("scène {} : {} objets", sceneName(), scene->objectCount());
        else
            etat.scene = "pas de scène";
        if (!loadingTarget().empty()) // un changement de scène attend que la suivante soit prête
            etat.scene += std::format(" (attend {} : {:.0f} %)", loadingTarget(), sceneProgress(loadingTarget()).fraction * 100.0f);
    }
};
