// Exemple complet de l'API simple d'Orosmo. À lire dans cet ordre :
//   1. ce fichier            les scènes du jeu et les réglages
//   2. sauvegarde.hpp        ce qui est gardé d'une scène à l'autre, et sur le disque
//   *  compteur.hpp          un Monitor : le compteur d'images, par-dessus toutes les scènes
//   *  sauvegarde_auto.hpp   un Service : un travail à part, sur son propre fil
//   3. scenes/menu.hpp       un menu (.cui), souris / clavier / manette, changement de scène
//   4. scenes/balle.hpp      la physique à rythme fixe
//   5. scenes/collecte.hpp   un petit jeu : actions et axes, déplacements, création et destruction d'objets, caméra, lumières, affichage
//   *  scenes/chargement.hpp un écran de chargement : montré quand la scène demandée n'est pas encore prête
#include <orosmo/orosmo.hpp> // le seul en-tête du moteur

#include "compteur.hpp"
#include "sauvegarde.hpp"
#include "sauvegarde_auto.hpp"
#include "scenes/balle.hpp"
#include "scenes/chargement.hpp"
#include "scenes/collecte.hpp"
#include "scenes/menu.hpp"

using namespace oro; // plus de préfixe : Game, Scene, Key, Color...

int main(int argc, char **argv)
{
    Game game("Exemple Orosmo", argc, argv); // argc / argv : --help, --api opengl, --headless...

    game.setWindowSize(1280, 720);
    game.setPhysicsRate(60); // rythme de fixedUpdate, sauf si une scène en demande un autre

    game.enableShadows(ShadowQuality::High); // Low, Medium, High ; le soleil projette, toutes les formes reçoivent

    // Les actions communes à toutes les scènes (chaque scène ajoute les siennes dans `static void actions`).
    game.actions().add("retour", {Key::Escape, Pad::Start});

    // Une scène est construite à chaque fois qu'on y entre, détruite quand on la quitte.
    game.addScene<Menu>("menu");
    game.addScene<Balle>("balle");
    game.addScene<Collecte>("collecte");
    game.addScene<Chargement>("chargement");

    // Changer vers une scène qui se prépare encore (`prepareScene`, `static void preload`) : l'écran de chargement est montré
    // jusqu'à ce qu'elle soit prête. Sans ce réglage, la scène actuelle continue (un appel peut aussi choisir autrement :
    // `changeScene("balle", {.whileLoading = WhileLoading::Stay})`).
    game.setLoadingScene("chargement");

    // À côté des scènes, du début à la fin ; on peut en ajouter plusieurs. Tout démarre avec `run`.
    game.addMonitor<Compteur>();
    game.addService<SauvegardeAuto>();

    // Préparer des données avant de lancer : `data<T>()` rend toujours le même objet.
    game.data<Sauvegarde>().charger();

    return game.run("menu");
}
