// Les scènes du test de `orosmo bake` (bibliothèque de jeu en debug, liées au programme en release).
#include "scenes/pieces.hpp"

OROSMO_SCENES(scenes)
{
    scenes.addScene<Menu>("menu");       // aucun fichier : sautée par `orosmo bake`
    scenes.addScene<Salle>("salle");     // assets/lighting/salle.oglight
    scenes.addScene<Couloir>("couloir"); // assets/lighting/couloir.oglight
    scenes.addScene<Atelier>("atelier"); // assets/lighting/atelier.oglight (lightmaps, M10 L7c-7)
}
