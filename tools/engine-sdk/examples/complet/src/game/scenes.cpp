// Les scènes du jeu et le moniteur. En debug (`make`, `make run`), ce fichier va dans la bibliothèque de jeu
// (bin/debug/game.so, .dll, .dylib) : on modifie une scène, on appuie sur F5 dans le jeu (ou on le lance avec `--reload auto` :
// à chaque enregistrement) et elle est recompilée et rechargée sans fermer la fenêtre ; la scène continue avec les valeurs
// qu'elle nomme (OROSMO_KEEP). `make release` la lie dans le programme, comme tout autre fichier.
#include "compteur.hpp"
#include "scenes/balle.hpp"
#include "scenes/chargement.hpp"
#include "scenes/collecte.hpp"
#include "scenes/menu.hpp"
#include "scenes/reglages.hpp"

OROSMO_SCENES(scenes)
{
    // Une scène est construite à chaque fois qu'on y entre, détruite quand on la quitte.
    scenes.addScene<Menu>("menu");
    scenes.addScene<Balle>("balle");
    scenes.addScene<Collecte>("collecte");
    scenes.addScene<EcranReglages>("reglages"); // volumes, ombres, vsync, compteur, commandes
    scenes.addScene<Chargement>("chargement"); // l'écran de chargement (game.setLoadingScene dans main.cpp)
    // À côté des scènes, du début à la fin (rechargé lui aussi).
    scenes.addMonitor<Compteur>();
}
