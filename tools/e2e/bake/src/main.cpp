// M10 L7b : projet de test de `orosmo bake` (make e2e-bake, make e2e-init). Deux scènes déclarent chacune un fichier
// d'éclairage précalculé (`salle`, `couloir`), une n'en déclare pas (`menu`, la première) : `orosmo bake` cuit les deux fichiers
// sous assets/lighting/, une exécution du jeu par scène.
#include <orosmo/orosmo.hpp>

int main(int argc, char **argv)
{
    oro::Game game("bake", argc, argv);
    game.enableBakedLighting();
    game.addScenes(oro::projectScenes()); // src/game/scenes.cpp
    return game.run("menu");
}
