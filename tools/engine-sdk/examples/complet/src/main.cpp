// Exemple complet de l'API simple d'Orosmo. À lire dans cet ordre :
//   1. ce fichier            les réglages du jeu ; game/scenes.cpp : la liste des scènes (rechargées en direct, F5)
//   2. sauvegarde.hpp        ce qui est gardé d'une scène à l'autre, et sur le disque
//   *  compteur.hpp          un Monitor : le compteur d'images, par-dessus toutes les scènes
//   *  sauvegarde_auto.hpp   un Service : un travail à part, sur son propre fil
//   3. scenes/menu.hpp       un menu (.cui), souris / clavier / manette, changement de scène
//   4. scenes/balle.hpp      la physique à rythme fixe
//   5. scenes/collecte.hpp   un petit jeu : actions et axes, déplacements, création et destruction d'objets, caméra, lumières, affichage
//   *  scenes/chargement.hpp un écran de chargement : montré quand la scène demandée n'est pas encore prête
//   *  scenes/reglages.hpp   un écran de réglages : volumes, ombres, vsync, compteur, commandes (gardés dans reglages.txt)
#include <orosmo/orosmo.hpp> // le seul en-tête du moteur

#include "sauvegarde.hpp"
#include "sauvegarde_auto.hpp"

#include <string>
#include <string_view>

using namespace oro; // plus de préfixe : Game, Scene, Key, Color...

// `--scene <nom>` : commencer par cette scène au lieu du menu (une capture de l'écran de réglages : `--scene reglages`).
// Option de cet exemple, pas du moteur : retirée de argc / argv avant que le moteur lise les siennes.
static std::string premiereScene(int &argc, char **argv)
{
    for (int i = 1; i + 1 < argc; ++i)
        if (std::string_view(argv[i]) == "--scene")
        {
            std::string nom = argv[i + 1];
            for (int j = i; j + 2 <= argc; ++j) // argv[argc] (nul) est recopié aussi
                argv[j] = argv[j + 2];
            argc -= 2;
            return nom;
        }
    return {};
}

int main(int argc, char **argv)
{
    const std::string premiere = premiereScene(argc, argv);
    // Les réglages du joueur (écran « Réglages ») : les ombres et la vsync se choisissent avant d'ouvrir la fenêtre.
    Reglages joueur;
    joueur.charger();

    // Les réglages sans setter sur Game (thème, vsync, HDR, police...) passent par simpleSettings.
    auto reglages = Game::simpleSettings("Exemple Orosmo");
    reglages.theme = "themes/argile.json"; // thème de l'interface : la nuit chaude du site (défaut : dark)
    reglages.vsync = joueur.vsync;
    Game game(std::move(reglages), argc, argv); // argc / argv : --help, --api opengl, --headless...

    game.setWindowSize(1280, 720);
    game.setPhysicsRate(60); // rythme de fixedUpdate, sauf si une scène en demande un autre

    // Low, Medium, High (le réglage du joueur, High par défaut) ; le soleil projette, toutes les formes reçoivent.
    game.enableShadows(static_cast<ShadowQuality>(joueur.ombres));

    // Les actions communes à toutes les scènes (chaque scène ajoute les siennes dans `static void actions`).
    game.actions().add("retour", {Key::Escape, Pad::Start});

    // Les scènes et le moniteur de game/scenes.cpp : en debug, recompilés et rechargés sans fermer le jeu (F5, ou --reload auto).
    game.addScenes(projectScenes());

    // Changer vers une scène qui se prépare encore (`prepareScene`, `static void preload`) : l'écran de chargement est montré
    // jusqu'à ce qu'elle soit prête. Sans ce réglage, la scène actuelle continue (un appel peut aussi choisir autrement :
    // `changeScene("balle", {.whileLoading = WhileLoading::Stay})`).
    game.setLoadingScene("chargement");

    // À côté des scènes, du début à la fin ; on peut en ajouter plusieurs. Tout démarre avec `run`.
    game.addService<SauvegardeAuto>();

    // Préparer des données avant de lancer : `data<T>()` rend toujours le même objet.
    game.data<Sauvegarde>().charger();
    game.data<Reglages>() = joueur;
    game.setVolume(Mix::Master, static_cast<float>(joueur.general) / 100.0f); // 1 : le son tel qu'il est enregistré
    game.setVolume(Mix::Music, static_cast<float>(joueur.musique) / 100.0f);
    game.setVolume(Mix::Effects, static_cast<float>(joueur.effets) / 100.0f);

    if (!premiere.empty())
        return game.run(premiere);

    return game.run("menu");
}
