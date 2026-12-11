// M10 L7b : projet de test de `orosmo bake` (make e2e-bake, make e2e-init). Deux scènes déclarent chacune un fichier
// d'éclairage précalculé (`salle`, `couloir`), une n'en déclare pas (`menu`, la première) : `orosmo bake` cuit les deux fichiers
// sous assets/lighting/, une exécution du jeu par scène. M10 L7c-7 : une troisième (`atelier`) n'a que des lightmaps ; la variable
// d'environnement BAKE_E2E_SCENE fait démarrer le jeu sur une scène (relecture du fichier cuit, tools/e2e_bake.py).
#include <orosmo/orosmo.hpp>

#include <cstdlib>

int main(int argc, char **argv)
{
    oro::Game game("bake", argc, argv);
    game.enableBakedLighting();
    game.addScenes(oro::projectScenes()); // src/game/scenes.cpp
    const char *first = std::getenv("BAKE_E2E_SCENE");
    return game.run(first != nullptr && *first != '\0' ? first : "menu");
}
