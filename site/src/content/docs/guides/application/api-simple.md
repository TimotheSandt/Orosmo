---
title: "L'API simple : un jeu en scènes"
description: "Écrire un jeu avec oro::Game et oro::Scene : formes, lumières, clavier et manette, physique à rythme fixe, changement de scène et données conservées."
sidebar:
  order: 1
---

La façon la plus courte d'écrire un jeu : un seul en-tête, `<orosmo/orosmo.hpp>`, et des **scènes**. Cette couche s'appuie
sur [`app::Application`](/guides/application/facade/), qui reste accessible par `app()` pour les besoins précis. Toutes les fonctions, avec leur signature : [Référence de l'API simple](/reference/api-simple/).

## Un jeu complet

```cpp
#include <orosmo/orosmo.hpp>
using namespace oro;

struct Level : Scene
{
    Entity ball{};
    float speedY = 0.0f;

    void start() override // une fois, à l'entrée dans la scène
    {
        ball = sphere({.position = {0, 3, 0}, .color = Color::orange});
        plane({.size = {10, 1, 10}, .color = Color::green});
        sunLight({-0.6f, -0.8f, -0.5f});
        ambientLight(0.3f);
        placeCamera({0, 3, 8}, {0, 1, 0});
    }

    void fixedUpdate(float dt) override // la physique : rythme fixe, quel que soit l'affichage
    {
        speedY -= 9.81f * dt;
        position(ball).y += speedY * dt;
        if (position(ball).y < 0.5)
        {
            position(ball).y = 0.5;
            speedY = -speedY * 0.8f;
        }
    }

    void update(float) override // une fois par image
    {
        if (keyPressed(Key::Space) || padPressed(Pad::A))
            speedY = 5.0f;
        if (keyPressed(Key::Escape))
            quit();
    }
};

int main(int argc, char **argv)
{
    Game game("Balle", argc, argv);
    game.addScene<Level>("level");
    return game.run("level");
}
```

Le moteur n'a pas de moteur physique : la gravité et les collisions sont les vôtres, comme ci-dessus.

## Une scène

| Fonction | Quand |
| --- | --- |
| `start()` | une fois, à l'entrée : créer les objets (pas dans le constructeur) |
| `fixedUpdate(dt)` | à rythme fixe : mouvements, collisions, règles |
| `update(dt)` | une fois par image : caméra, effets, interface |
| `stop()` | une fois, avant la destruction |

- **Objets** : `cube`, `sphere`, `plane` (`position`, `size`, `color`), `position(e)`, `setRotation`, `setScale`, `destroy`.
  Ne gardez pas la référence rendue par `position(e)` : créer ou détruire un objet la déplace. Chaque objet créé se règle aussi
  en chaîne (`cube({...}).setShadow(...)`, voir [Objets chaînés](#objets-chaînés--entity)) et peut entrer dans un groupe
  (`group("decor")`).
- **Lumières et caméra** : `sunLight`, `pointLight`, `spotLight`, `ambientLight`, `placeCamera` ; lueur (`setGlow`) et bloom (`Game::setBloom`).
- **Entrées** : `keyDown` / `keyPressed` / `keyReleased`, `mouseDown`, `mousePosition`, `padDown` / `padPressed`,
  `leftStick`, `rightStick`. Un appui lu dans `fixedUpdate` n'est vu que par un seul pas.

## Plusieurs scènes

```cpp
game.addScene<Menu>("menu");
game.addScene<Level>("level");
return game.run("menu");
```

`changeScene("level")` prend effet au début de l'image suivante. La scène quittée est détruite avec ses objets, ses lumières
et sa vue. Ce qui doit survivre (score, inventaire, réglages) va dans `data<T>()` :

```cpp
struct Save { int score = 0; };
data<Save>().score += 10;
```

## Préparer une scène sans figer le jeu

Sans rien de plus, une scène lit ses fichiers (modèles, objets, groupes, textures, sons) dans son `start` : le jeu fige le temps
du changement. Pour l'éviter, la scène déclare ce qu'elle utilisera, comme ses actions et ses sons, ou le moteur l'apprend en
jouant en debug ([préchargement appris](#sans-écrire-de-preload--le-préchargement-appris)).

**À quoi sert `preload`** : c'est la liste des fichiers que la scène va demander. Elle ne crée rien et ne change rien au code de
`start` ; elle dit seulement au moteur quoi lire et fabriquer **avant** que la scène en ait besoin. Le moteur s'en sert pour
préparer la scène pendant qu'une autre tourne (`prepareScene`), pour savoir s'il y a quelque chose à attendre au changement
(`WhileLoading`). Ce qui n'est pas dans la liste est lu au moment où `start` le demande, comme sans préparation : le jeu fige ce
temps-là. Ce qui peut arriver un peu plus tard n'a pas besoin d'y être : il se demande dans `desyncStart` (plus bas).

```cpp
struct Level : Scene
{
    static void preload(Preload &p)
    {
        p.model("modeles/arbre.glb", 3);   // model("modeles/arbre.glb") appelé 3 fois : 3 faits d'avance
        p.object("props/rocher");          // object("props/rocher")
        p.group("rochers");                // loadGroup("rochers")
        p.texture("textures/sol.png");     // Shape::texture
        p.sound("sons/musique.ogg");       // playMusic ; les sons de `static void sounds` sont ajoutés tout seuls
    }
    void start() override { /* les mêmes appels qu'avant, rien à changer */ }
};
```

puis un menu la prépare pendant qu'il tourne, et montre où elle en est :

```cpp
void start() override { prepareScene("level"); showMenu(cui::MenuView{.state = &etat}); }
void update(float) override
{
    const SceneProgress p = sceneProgress("level");   // p.fraction : 0 à 1 ; p.current : ce qui est lu ou fait
    etat.avancement = p.fraction;                      // la vue .cui ne fait que l'afficher
    if (etat.jouer)
        changeScene("level");                          // prête : immédiat ; pas encore : voir « Changer vers une scène pas prête »
}
```

Les fichiers sont lus et décodés sur un fil à part ; les modèles et textures sont faits sur le fil principal, quelques
millisecondes par image (`game.setPrepareBudget(4.0f)`, en millisecondes) ; le préchauffage des formes est fait aussi. Au
changement, `start` reprend tout cela sans rien relire (`game.loadStats()` le compte). Un fichier manquant met la préparation en
erreur (`p.state == PrepareState::Failed`, `p.error` donne le fichier) sans arrêter le jeu ; `changeScene` charge alors la scène
comme avant, et l'erreur arrête le jeu comme avant. Une scène préparée et jamais lancée garde ce qui a été fait jusqu'à
`dropPreparedScene("level")` ou la fin du jeu.

### Changer vers une scène pas prête

Quand `changeScene` vise une scène qui a quelque chose à préparer (un `preload`, un préchargement appris, ou des sons déclarés
pas encore lus) et qui
n'est pas prête, trois façons d'attendre, au choix (`WhileLoading`). Une scène prête, ou sans rien à préparer, démarre toujours
tout de suite.

**1. Un écran de chargement** : une scène ordinaire, montrée pendant la préparation. Le moteur passe à la scène attendue dès
qu'elle est prête.

```cpp
game.addScene<Chargement>("chargement");     // dans un projet --simple : scenes.addScene<Chargement> dans src/game/scenes.cpp
game.setLoadingScene("chargement");         // pour tout le jeu ; ou par appel : changeScene("level", {.loadingScene = "chargement"})

struct Chargement : Scene
{
    ChargementState etat;
    void start() override { showView(cui::ChargementView{.state = &etat}); }
    void update(float) override
    {
        const SceneProgress p = sceneProgress(loadingTarget()); // loadingTarget() : la scène attendue
        etat.avancement = p.fraction;                           // la vue .cui ne fait que l'afficher
    }
};
```

**2. La scène lancée tout de suite, avec son propre chargement** : elle est faite, mais son `start` attend ; à chaque image,
`loading` est appelée à la place d'`update` (pas de `fixedUpdate`), puis `start` quand tout est prêt.

```cpp
changeScene("level", {.whileLoading = WhileLoading::StartAnyway}); // ou game.setWhileLoading(WhileLoading::StartAnyway)

struct Level : Scene
{
    void loading(const SceneProgress &p, float dt) override { /* une vue, une barre, une animation */ }
    void start() override { /* tout est prêt : rien n'est relu */ }
};
```

**3. La scène actuelle demande la suivante et choisit quand partir** (une porte qui s'ouvre, une fin de partie) :

```cpp
prepareScene("level");                       // elle se prépare, le jeu continue
if (sceneReady("level")) { /* ... */ }       // ou le rappel ci-dessous
void onSceneReady(std::string_view scene) override { porteOuverte = true; } // une fois, quand elle est prête
changeSceneWhenReady("level");               // part dès qu'elle est prête (et la prépare si ce n'est pas fait)
```

Sans réglage, `changeScene` garde le comportement d'avant (`WhileLoading::Stay`) : une scène en préparation est attendue sans
rien montrer, la scène actuelle continue ; une scène qui n'a pas été préparée démarre tout de suite et lit ses fichiers (le jeu
fige ce temps). Un nouveau `changeScene` pendant l'attente la remplace (la scène attendue reste préparée). Si la préparation
échoue (fichier manquant), l'attente s'arrête et la scène démarre comme sans préparation : l'erreur arrête le jeu, avec son
message. Les `Monitor` continuent pendant l'attente ; `loadingTarget()` leur dit ce qui est attendu, et `currentScene()` est
nul tant qu'une scène lancée tout de suite attend son `start`.

### Ce qui peut venir après : `desyncStart`

Une scène range ce qu'elle crée en deux méthodes, appelées l'une après l'autre dans la même image :

- `start()` : l'**essentiel**, ce qu'il faut dès la première image (le sol, le joueur, ce que les règles touchent). La scène
  l'attend, comme toujours (préparé d'avance avec `preload`, ou lu tout de suite).
- `desyncStart()` : ce qui peut arriver **un peu plus tard** sans casser le jeu (décor, objets lointains, ambiance). Rien
  n'attend : chaque fichier pas encore lu part en lecture en arrière-plan (un fil lit, le fil principal fabrique dans le budget de
  `setPrepareBudget`), qu'il soit dans `preload` ou non. Puis `update` et `fixedUpdate` comme d'habitude.

`changeScene` et les façons d'attendre (`WhileLoading`) ne changent pas : `desyncStart` vient après `start`, quelle que soit la
façon dont la scène a été lancée.

```cpp
struct Level : Scene
{
    Entity joueur, arbre;
    Group rochers;
    bool joueurPres = false;
    void start() override
    {
        plane({.size = {40.0f, 1.0f, 40.0f}});                                 // l'essentiel : là dès la première image
        joueur = model("modeles/joueur.glb");
    }
    void desyncStart() override
    {
        arbre = model("modeles/arbre.glb", {.position = {3.0f, 0.0f, 0.0f}});  // rendu tout de suite, maillage plus tard
        arbre.setName("arbre").setShadow(Shadow::Hero);                        // gardé, fait à son arrivée
        rochers = loadGroup("rochers");                                        // le groupe tout de suite, ses objets plus tard
        playMusic("sons/vent.ogg");                                            // joue dès que son fichier est lu
    }
    void update(float) override
    {
        if (ready(arbre)) { /* son maillage est là */ }
        if (!desyncReady()) { /* une petite icône « chargement du décor » */ }
        if (joueurPres && !need(arbre)) { /* pas encore là : il passe en tête de la file */ }
    }
};
```

- `model`, `object`, une forme avec `texture` : l'objet est rendu tout de suite, à sa place, mais invisible et sans ombre jusqu'à
  l'arrivée de son maillage (une forme texturée attend sa texture : elle n'apparaît pas d'abord en couleur unie). C'est le même
  objet ensuite : le maillage est greffé dessus. Position, échelle, rotation, nom, groupe marchent tout de suite ; les autres
  réglages (`setShadow`, `setVisible`, `setLod`, `play`, `setAcoustic`...) sont gardés et faits dans l'ordre à l'arrivée.
- `loadGroup` : le `Group` tout de suite, vide ; ses objets arrivent avec son fichier. Ce que la scène a réglé sur le groupe
  entre-temps l'emporte sur les `defaults` du fichier, un déplacement fait entre-temps les déplace.
- `playSound`, `playMusic` d'un fichier pas encore lu : il joue dès que son fichier est lu (l'appel rend un `Sound` vide). Le
  même son demandé ailleurs (dans `update`...) avant son arrivée n'est **pas** joué : en retard, il tomberait à côté (une ligne
  dans le journal en debug, une fois par son, compté dans `loadStats().soundsSkipped`). Les sons déclarés (`static void sounds`)
  sont toujours lus avant `start`.
- Tout arrive dans l'ordre des appels. Un fichier déjà là (préparé par `preload`, lu par une scène d'avant) est fait tout de
  suite, sans attendre.

Pour suivre ce qui arrive :

| Appel | Ce qu'il fait |
|---|---|
| `ready(objet)`, `ready(groupe)`, `ready("son")` | vrai quand il est arrivé (ou n'a pas été demandé dans `desyncStart`) |
| `desyncReady()` | vrai quand tout ce que `desyncStart` a demandé est arrivé : une valeur à lire, à n'importe quelle image |
| `need(objet)` (et groupe, son) | `ready`, et sinon le passe en tête de la file : lu et fait avant les autres |
| `loadNow(objet)` (et groupe, son) | le fait tout de suite, sur le fil principal : cette image l'attend (un à-coup). En debug, une ligne « arbre.glb loaded by force at picture N, X ms » |

En debug, lire ce que donne le fichier d'un objet pas encore arrivé (`animations`, `Group::members`, `Group::name`, un `find`
qui ne trouve rien pendant qu'un groupe attend) écrit une ligne qui nomme l'objet, l'appel et l'image, une fois par objet et par
appel ; utilisé dès la première image, la ligne conseille de le créer dans `start()`.

Quitter la scène avant la fin arrête la lecture : rien n'arrive ensuite, ce qui avait été fait est libéré. Un fichier qui manque
arrête le jeu à son arrivée, comme `model` l'a toujours fait. Une scène relancée par un rechargement (`--reload-scene restart`)
refait `start` puis `desyncStart` ; gardée (`keep`), ce qui attendait continue d'arriver. Un `Monitor` n'a pas de `desyncStart`.

**Tester les retards** (options de lancement seulement, jamais dans le code du jeu, jamais par défaut ; refusées avec un message
dans la version finale du jeu, `make release` ou `orosmo build --release`, même si le jeu a gardé ses outils de debug avec
`setDebugTools(true)`) :

```bash
./bin/debug/main --desync-delay 3                       # tout ce que desyncStart (et inBackground, background) demande arrive 3 s plus tard
./bin/debug/main --desync-delay 1..4 --desync-seed 7    # entre 1 et 4 s, tiré pour chaque objet : l'ordre change
./bin/debug/main --desync-delay never                   # rien n'arrive, sauf par loadNow
```

Le tirage est le même pour la même graine (`--desync-seed`, 1 par défaut), sur toutes les plateformes. `--help` les rappelle.

### Charger et calculer en arrière-plan depuis `update`

Un fichier lourd demandé en cours de jeu (`model`, `object`, `loadGroup` dans `update`) est lu sur le fil principal : l'image
l'attend. Deux façons de ne pas bloquer la boucle :

**1. `inBackground` : les règles de `desyncStart`, où l'on veut.** Ce que le bloc demande suit exactement les règles de
`desyncStart` : l'appel rend la main tout de suite, l'objet est là (invisible) et reçoit son maillage à l'arrivée, ce qu'on lui
demande entre-temps est fait à l'arrivée, un son joue quand son fichier est lu, et `ready`, `need`, `loadNow`, `desyncReady`
marchent dessus.

```cpp
void update(float) override
{
    if (pressed("boss"))
        inBackground([&] {
            boss = object("ennemis/boss", {.position = {0.0f, 0.0f, -20.0f}}); // rendu tout de suite, rempli plus tard
            boss.setShadow(Shadow::Hero);                                      // fait à son arrivée
            playSound("sons/rugissement.ogg");                                  // joue quand il est lu
        });
    if (!ready(boss)) { /* « le boss arrive... » */ }
}
```

Le bloc s'exécute tout de suite, sur le fil principal ; seule la lecture des fichiers part en arrière-plan. Il marche depuis
`update`, `fixedUpdate`, `start`, `desyncStart` et les rappels du fil principal (`after`, `onMainThread`, `then`). Quitter la
scène arrête la lecture ; `--desync-delay` s'applique (compté depuis l'appel). Ce qui est demandé ainsi après `start` n'est pas
appris par le préchargement. Dans un `Monitor` (ou une scène pas encore démarrée), le bloc est fait comme d'habitude, une ligne
dans le journal le dit.

**2. `background(...).then(...)` : un vrai travail sur un fil, puis la suite sur le fil principal.** Calculer, lire et décoder des
fichiers sur un fil, puis, une image plus tard au plus tôt, créer les objets sur le fil principal. Par exemple, remplacer la
voiture par celle qu'on vient de lire :

```cpp
if (pressed("changer"))
    background([](oro::Loader &load) {           // sur un fil : calculs, lecture et décodage de fichiers, jamais le moteur
        return load.model("voiture_rouge.glb");
    }).then([this](oro::Loaded voiture) {        // ensuite sur le fil principal (une image plus tard au plus tôt)
        oro::Entity nouvelle = object(voiture);  // création sur le GPU ici, courte : le fichier n'est pas relu
        nouvelle.setPosition(car.position());
        destroy(car);
        car = nouvelle;                          // la voiture est remplacée
    });
```

- Le travail prend un `Loader &` ou rien, et rend n'importe quelle valeur (ou rien) : `background([seed] { return
  genererNiveau(seed); }).then([this](Niveau n) { ... })`. Il ne touche jamais le moteur (refusé, comme sur tout fil du jeu) :
  ses propres valeurs, le `Loader`, `publish` / `read`.
- `Loader` lit et décode comme le feraient les appels de la scène (mêmes chemins, même dossier d'assets), sans rien créer :
  `load.model(fichier)`, `load.object(nom)`, `load.group(nom)`, `load.texture(fichier)`, `load.sound(fichier)`. Dans `then`,
  `object(loaded)` (un objet ou un modèle lu), `model(loaded)`, `loadGroup(loaded)` en font des objets ; `use(loaded)` rend prête
  une texture ou un son (`cube({.texture = tex.name()})`, `playSound(son.name())`). Rien n'est relu.
- `then` vient au début d'une image après celle de l'appel, quand le travail est fini ; plusieurs finis à la même image : dans
  l'ordre des appels de `background`, quel que soit le fil qui a fini le premier.
- `background` rend un `Job` à garder si l'on veut : `cancel()` (le `then` ne viendra pas ; un travail en cours voit
  `load.stopRequested()`), `done()`, `cancelled()`.
- Quitter la scène annule ses travaux : `then` n'est jamais appelé après. Un travail en cours est **attendu** avant que la scène
  parte (les appels du `Loader` s'arrêtent tout de suite ; un long calcul à vous regarde `load.stopRequested()`). Ceux d'un
  `Monitor` continuent d'une scène à l'autre.
- Rechargement des scènes : les travaux en cours sont annulés (ceux qui tournent sont attendus) et aucun `then` de l'ancien code
  n'est appelé ; `reloaded()` les relance, comme `after`.
- Erreur : un fichier illisible (un `Loaded` rendu qui n'est pas `ok()`) ou une exception du travail. Avec
  `.onError([](const std::string &message) { ... })`, le message arrive là sur le fil principal et le jeu continue ; sans, le jeu
  s'arrête avec le message, comme `model` d'un fichier qui manque. Un `Loaded` qui n'est pas `ok()` donné à `object` arrête le
  jeu de même ; `loaded.ok()` et `loaded.error()` permettent de choisir avant.
- Les travaux tournent sur une petite réserve de fils (2 par défaut, `game.setBackgroundThreads(n)`), pas un fil par appel ;
  `--desync-delay` s'applique aussi (`never` : `then` ne vient jamais).
- Dans l'exemple complet (`tools/engine-sdk/examples/complet`, scène `Collecte`), un rocher-trophée est lu ainsi à 10 pièces ;
  le `Job` gardé dans la scène dit s'il faut le redemander (`lecture.done()`, vrai aussi après un rechargement qui l'a annulé).

### Sans écrire de `preload` : le préchargement appris

Il suffit de **jouer en debug**. Pendant une partie (`make run`, `./bin/debug/main`), le moteur note ce que charge chaque scène
(modèles, objets, groupes, textures, sons) dans `start` et dans `desyncStart`, dans l'ordre de première utilisation. Ce que
`update`, `fixedUpdate` ou un rappel charge plus tard n'est pas noté : on ne précharge que ce qui sert au début (un jeu de
voitures qui n'en charge qu'une à la fois ne précharge pas les autres). Quand on quitte la scène, il l'écrit dans
**un fichier par scène** : `assets/preload/<scène>.preload.json`. Ensuite, en debug comme dans la version finale, une scène se
prépare d'après son fichier (`prepareScene`, `changeScene` avec un écran de chargement ou `StartAnyway`,
`changeSceneWhenReady`) :

- la scène n'**attend que la partie `start`** (avec ce que liste un `static void preload`, qui reste possible) ;
- la partie `desyncStart` se charge **en arrière-plan**, dans l'ordre appris : quand la scène appelle `desyncStart`, ce qu'elle
  demande est déjà en route ou prêt. Préparée d'avance, cette partie avance doucement tant que la scène n'est pas la scène
  courante (`game.setPrepareDesyncBudget(ms)`, 1 ms par image par défaut, pour ne pas ralentir la scène qui joue).

```json
{
  "version": 1,
  "about": "...",
  "scene": "level",
  "start": [
    {"kind": "model", "name": "modeles/joueur.glb", "copies": 1}
  ],
  "desyncStart": [
    {"kind": "group", "name": "rochers", "copies": 1}
  ]
}
```

Les fichiers se gardent avec le projet (`git add assets/preload`) : ni date ni compteur, réécrits seulement s'ils changent.
Le format est simple à écrire par un outil ([format](/reference/api-simple/#préchargement-appris-en-jouant-lots-33-et-36)).
Le fichier porte le **nom de la scène**, tel quel : `Menu` → `Menu.preload.json`, `Niveau été` → `Niveau été.preload.json`.
Le nom d'une scène doit donc pouvoir être un nom de fichier partout : ni `/ \ : * ? " < > | %` ni caractère de contrôle, ni point
ni espace au début ou à la fin, pas un nom réservé de Windows (`CON`, `NUL`, `COM1`…), 200 octets au plus ; et deux scènes ne
peuvent pas différer seulement par la casse (`Menu` et `menu`), car Windows et macOS n'en feraient qu'un fichier. Sinon le jeu
refuse de démarrer et dit quoi changer :

```text
run: scene names "Menu" and "menu" differ only by case : their preload files would be one on Windows and macOS : rename one of them
```

Les fichiers écrits avant cette règle (`%4Denu.preload.json`) sont renommés une fois au lancement en debug (un avertissement :
validez le changement).
Chaque partie remplace ce qui a été appris (ce qui n'a pas servi en sort) et garde le plus grand nombre de copies ; si plus
d'**un tiers** a changé (le code de la scène a été refait), tout repart de cette partie, avec un avertissement. Pour
réapprendre une scène exprès : `./bin/debug/main --relearn level` (ou `--relearn all`, ou `game.relearn("level")`) puis jouer
normalement. Au lancement en debug, le journal nomme les scènes jamais analysées et les fichiers d'aucune scène (scène
renommée ou supprimée).

**Version finale** : `make release` compile chaque fichier en `bin/release/assets/preload/<scène>.preload.asset` (comme les
autres `.asset`) ; le jeu final le lit sans analyser de JSON. Un ancien fichier `assets/preload.learned.json` (lot 33) est
converti une fois en fichiers par scène au premier lancement en debug, puis supprimé.

**Test automatique** : `make test-scenes` joue chaque scène 120 images, sans fenêtre et sans entrée, et réapprend leurs fichiers
(même chose : `./bin/debug/main --test-scenes`, ou `game.testScenes()` dans le code). Il ne voit pas ce que seul un joueur
atteint : c'est la différence avec `--relearn`, qui se joue à la main. Par défaut, `make release` ne joue que les scènes
**jamais analysées** (`--test-new-scenes` ; un échec n'arrête pas le build), puis nomme celles qui restent sans fichier.

Le réglage est dans `config.mk` du projet :

```make
OROSMO_PRELOAD ?= learn test   # learn : le debug apprend ; test : make release joue les scènes nouvelles ; off : ni l'un ni l'autre
```

`make release OROSMO_PRELOAD=learn` saute le test une fois ; `game.setLearnPreload(false)` coupe l'apprentissage dans le code.

## Modifier les scènes en direct

En debug et dev, les scènes d'un projet `orosmo init --simple` sont dans la **bibliothèque de jeu** (`bin/debug/game.so`) :
le programme la reconstruit et la recharge **sans se fermer**. La liste des scènes s'écrit une fois, dans `src/game/scenes.cpp`,
et `main` la prend :

```cpp
// src/game/scenes.cpp : compilé dans la bibliothèque de jeu (lié dans l'exécutable en version finale)
#include "scenes/level.hpp"

OROSMO_SCENES(scenes)
{
    scenes.addScene<Level>("level");
    scenes.addMonitor<Counter>(); // les Monitor aussi
}
```

```cpp
// src/main.cpp
int main(int argc, char **argv)
{
    Game game("Balle", argc, argv);
    game.addScenes(projectScenes()); // pas d'addScene<Level> ici : l'exécutable garderait ce code
    return game.run("level");
}
```

**Quand** : `--reload manual` (par défaut) : F5, la commande `reload` de la console (F12) ou `make game` lancé à la main ;
`--reload auto` : un fichier de `src/` enregistré est recompilé après une seconde sans changement, puis rechargé ; `--reload off`.
Dans le code : `game.setHotReload(HotReload::Auto)`, `setReloadKey(Key::F6)`.

**Comment** : `--reload-scene keep` (par défaut) : la scène continue avec le nouveau code et garde ses objets, sa vue et les
valeurs qu'elle nomme ; `--reload-scene restart` : `stop`, puis `start` avec le nouveau code (`data<T>()` reste). Dans le code :
`game.setReloadScene(ReloadScene::Restart)`.

Une scène nomme ce qu'elle garde avec `OROSMO_KEEP` ; une structure gardée nomme aussi ses champs :

```cpp
struct HudState
{
    std::string line;
    int score = 0;
    OROSMO_KEEP(line, score)
};

struct Level : Scene
{
    HudState hud; // montré par la vue : en premier, il ne bouge pas quand on ajoute un champ plus bas
    Entity ball{};
    float speedY = 0.0f;
    OROSMO_KEEP(hud, ball, speedY)

    void reloaded() override { /* après un rechargement gardé : relancer every / startThread / after / onEnd */ }
    // ...
};
```

Les valeurs sont recopiées **par nom**, jamais octet par octet : un champ nouveau ou dont le type a changé prend sa valeur par
défaut (avec un message), un nombre se convertit (`int` en `float`...). Types gardés : booléens, entiers, réels, `enum class`,
`std::string`, `Vec2`/`Vec3`/`Vec4`, `Position`, `Quat`, `Color`, `Entity`, `Group`, `std::atomic`, `std::vector` /
`std::array` / `std::optional` de ces types, et structures qui ont leur `OROSMO_KEEP`. Une scène sans `OROSMO_KEEP`, dont la
classe a changé de nom, ou dont la vue pointe vers un champ qui a bougé, est relancée, avec un message.

Les fils de la scène (`every`, `startThread`) sont arrêtés avant le remplacement, les attentes d'`after` et les `onEnd` des
sons sont oubliés (ils exécuteraient le code de l'ancienne bibliothèque) : relancez-les dans `reloaded()`. Si la
compilation échoue, l'ancien code continue ; l'erreur s'affiche en haut à droite et dans le journal, et la correction suivante
recharge. Les vues `.cui` enregistrées sont reconstruites de la même façon. `game.reloadStats()` donne le nombre de
constructions et de rechargements et les durées (sur l'exemple complet : 8 s de compilation, 0,1 ms de remplacement).

## Actions

Dire ce que le joueur veut faire, à part des touches qui le disent. Une scène déclare les siennes dans une fonction
statique :

```cpp
struct Niveau : Scene
{
    static void actions(Actions &a)
    {
        a.add("sauter", {Key::Space, Pad::A});
        a.axis("avancer", Stick::LeftX);
        a.axis("avancer", Key::Left, Key::Right); // le même axe, au clavier aussi
    }

    void update(float) override
    {
        if (pressed("sauter")) { /* touche appuyée : une seule fois par appui */ }
        if (held("sauter")) { /* touche tenue : à chaque image tant qu'elle l'est */ }
        if (released("sauter")) { /* touche relâchée : une seule fois */ }
        const float x = value("avancer"); // -1 à 1
    }
};
```

Les actions communes se déclarent dans `main` (`game.actions().add("pause", {Key::Escape, Pad::Start})`) ; une action de
scène de même nom la masque. `bind("sauter", {Key::J})` change les touches en cours de jeu (depuis le fil principal). Un nom inconnu arrête le jeu en
debug et en dev ; la version finale le note une fois et continue. Un `Monitor` a les mêmes appels et peut déclarer ses
actions ; un `Service` a `pressed`, `held` et `released` (`pressed` / `released` : « appuyée / relâchée depuis mon dernier
passage »).

## Ombres

`game.enableShadows()` dans `main` : le soleil (`sunLight`) projette des ombres. Les cubes et les sphères en projettent,
toutes les formes en reçoivent.

```cpp
game.enableShadows(ShadowQuality::Medium);   // Low, Medium, High (défaut)

caisse.setShadow(Shadow::NoCast);            // cet objet n'en projette pas
sol.setShadow(Shadow::Static);               // il ne bouge pas...
soleil.setShadow(Shadow::Cached);            // ...son ombre est gardée, seul ce qui bouge est redessiné
soleil.setShadowResolution(2048);            // au plus 2048 px de côté, puissance de deux (0 : celle de la qualité)
soleil.setShadowPriority(1);                 // servie d'abord quand la place manque
caillou.setShadowMaxDistance(25.0f);         // au-delà de 25 m de la caméra, cet objet ne projette plus (0 : sans limite)
setShadowMaxDistance(80.0f);                 // tous les objets de la scène (game.setShadowMaxDistance : du jeu)
```

### Drapeaux d'ombre

`setShadow` prend des drapeaux que l'on combine avec `|`. **Seul ce qui est nommé change** : une sphère projette déjà son
ombre, un sol non ; `Shadow::Static` seul ne touche pas à cela.

| Sujet | Drapeaux | Pour |
| --- | --- | --- |
| projette une ombre | `Cast`, `NoCast` | formes, modèles, lumières (cubes et sphères : oui par défaut, sols : non) |
| reçoit les ombres | `Receive`, `NoReceive` | formes et modèles (tous reçoivent par défaut) ; `NoReceive` : aucune ombre ne l'assombrit, il projette toujours la sienne |
| ne bouge pas | `Static`, `Dynamic` | formes : l'ombre est dessinée une fois par une lumière en cache (voir plus bas) |
| cache d'une lumière | `Cached`, `Uncached` | lumières |
| image à soi | `Dedicated`, `Ordinary` | formes et modèles |
| réglages prêts | `Hero`, `Normal`, `Minor` | formes et modèles (voir plus bas) |

```cpp
const Entity soleil = sunLight({-0.5f, -0.8f, -0.4f}).setShadow(Shadow::Cached).setShadowResolution(2048);
balles.push_back(sphere({.color = Color::orange}).setShadow(Shadow::Dynamic | Shadow::Receive));
const Entity sol = plane({.size = {12, 1, 12}}).setShadow(Shadow::Static);       // reçoit seulement
sol.setShadow(Shadow::Cast);                                                       // en projette aussi
const Entity eau = plane({.position = {0, 0.1, 0}}).setShadow(Shadow::NoReceive); // aucune ombre dessus
```

`NoReceive` vaut pour toutes les ombres : cascades du soleil, ombres dédiées (`Hero`, `Dedicated`), lumières à deux images
(`setShadowResolution({.fixed, .moving})`) et projecteurs. Le moteur ne fait pas un autre programme pour cela : c'est un
bit de l'objet, lu par le shader qui reçoit les ombres, sur Vulkan comme sur OpenGL. Sur une lumière, `Receive` est
accepté sans effet et `NoReceive` est refusé.

Deux drapeaux contraires dans un appel (`Cast | NoCast`), un drapeau qui ne convient pas à l'objet (`Cached` sur une forme,
`Static` sur un modèle ou une lumière) : l'appel entier est refusé, un message est écrit et rien ne change.

**Ce que font `Cached`, `Static`, `Dedicated` et `Hero` / `Normal` / `Minor`, et ce qu'ils coûtent :**

- `Cached` (sur une lumière) : ses images d'ombre gardent la géométrie fixe dans une image à part ; à chaque mise à jour, cette
  image est recopiée et seuls les objets mobiles sont redessinés par-dessus. Rien ne bouge : rien n'est redessiné. La lumière
  ou la caméra bouge assez pour changer le cadrage : tout est redessiné, puis gardé de nouveau. Sans `Cached` (défaut), tout
  est redessiné à chaque mise à jour, et `Static` ne change rien.
- `Static` (sur une forme) : l'objet compte dans la géométrie fixe des lumières `Cached`. **S'il bouge quand même**, son ombre
  reste juste : le moteur garde une empreinte des objets fixes (identifiant et matrice de chacun), la voit changer, et
  **redessine toute la géométrie fixe** des images d'ombre concernées (chaque cascade du soleil qui le voit), à chaque image où
  il bouge. Aucun avertissement n'est écrit. C'est donc correct mais cher : un objet fixe qui bouge souvent annule le bénéfice
  du cache (et, avec deux résolutions, redessine l'image fine). Pour un objet qui bouge, gardez `Dynamic` (preuve :
  `tests/renderer/shadow_tests.cpp`, « ShadowFeature cache », où un objet fixe déplacé fait redessiner les deux vues).
- `Dedicated` : l'ombre du soleil de cet objet a sa propre image (voir plus bas) : une vue d'ombre de plus à dessiner, chaque
  fois que l'objet ou la lumière bouge.
- `Hero` / `Normal` / `Minor` : des raccourcis (ombre dédiée, ordinaire, ordinaire jusqu'à 15 m) ; `Minor` fait économiser
  au loin.

### Objets chaînés : `Entity`

Ce que `cube`, `sphere`, `plane`, `model` et les lumières rendent est un `oro::Entity` : l'identifiant du moteur plus la
scène d'où il vient. Tous ses réglages se chaînent et rendent l'objet : `setPosition`, `teleport`, `setScale`,
`setRotation`, `rotate`, `setVisible`, `setActive`, `setShadow`, `setShadowImportance`, `setShadowResolution`, `setShadowPriority`,
`setShadowMaxDistance`, `setLod`, `setShadowLod`. À lire : `position()`, `scale()`, `rotation()`, `visible()`, `active()`, `exists()`.
`destroy()` le détruit. Les anciens appels de la scène (`setPosition(e, ...)`, `setCastShadows`, `setStatic`,
`setShadowCached`...) existent toujours et font la même chose.

- Un `Entity` se copie (24 octets) et se garde (`std::vector<Entity>`), comme avant. Il se convertit sans effort depuis et
  vers l'identifiant du moteur (`orosmo::scene::Entity`) ; celui venu d'ailleurs ne connaît aucune scène : ses réglages
  chaînés ne font rien (un message est écrit), utilisez ceux de la scène.
- Quand la scène de l'objet est partie (changement de scène), ses réglages ne font rien non plus : jamais de pointeur qui
  pend. `exists()` dit `false`. Un `Entity` ne doit pas survivre à son `Game`.
- Ne pas écrire `liste.push_back(sphere(...)).setShadow(...)` : `push_back` ne rend rien. Réglez avant :
  `liste.push_back(sphere(...).setShadow(...))`, ou utilisez `emplace_back`.

### Groupes d'objets : `Group`

Un groupe réunit des objets d'une scène avec des réglages communs (rien à voir avec la scène du jeu, `oro::Scene`).

```cpp
Group decor = group("decor");                                 // le même nom rend le même groupe
decor.setShadow(Shadow::Static).setShadowMaxDistance(60.0f);  // pour tous ses objets
decor.plane({.size = {12, 1, 12}, .color = Color::green});    // créé dans le groupe : il a ses réglages
decor.cube({.position = {3, 0.75f, -1}}).setShadow(Shadow::Dedicated);   // son choix : le groupe n'y touche plus
decor.add(vieilArbre);                                        // un objet de la scène fait ailleurs
decor.setVisible(false);                                      // cache tout le décor, sauf ce qui a choisi autrement
decor.move({0, 0, -5});                                       // décale tout le groupe
```

- Le groupe peut ne pas définir un réglage (ombres : `Cast`, `Receive` / `NoReceive`, `Static`, `Dedicated`, `Hero`... ; `setShadowMaxDistance` ;
  `setLod` ; `setShadowLod` ; `setVisible` ; `setActive`). Ce qu'il ne définit pas, les objets le gardent. `decor.unset(GroupSetting::Visible)`
  : le groupe arrête de le définir, les objets gardent ce qu'ils ont.
- **Un objet qui règle lui-même une valeur la garde**, quoi que le groupe fasse ensuite. `objet.inherit(GroupSetting::Visible)`
  (ou `objet.inherit()` pour tout) lui fait reprendre celle du groupe.
- Un niveau seulement : un groupe contient des objets, pas des groupes. Un objet est dans un groupe au plus (l'ajouter à un autre
  l'y déplace). Lumières : `Group::add` accepte une lumière, mais le groupe ne règle pas leurs ombres.
- Sortir d'un groupe (`remove`, `dissolve`) : l'objet garde ce qu'il a à ce moment. Un objet détruit sort du groupe.
  `decor.destroy()` détruit les objets et le groupe ; `decor.dissolve()` ne retire que le groupe. Un groupe disparaît avec sa
  scène ; son `Group` ne fait plus rien (message écrit).
- `move` décale les objets du groupe, sauf ceux accrochés à un autre objet du groupe, qui le suivent. `setPosition` place
  l'origine du groupe (où il est : `position()`, (0, 0, 0) pour un groupe fait par `group`) et déplace tout de la différence.
- Pas de rotation ni d'échelle d'un groupe après coup : plusieurs sens possibles (pivot), voir G661. Un groupe lu dans un
  fichier (`loadGroup`, plus bas) les prend au chargement.

`setShadowLod` fait projeter l'ombre par un maillage plus simple au loin (voir [Détail selon la distance](#détail-selon-la-distance)).

### Ombres dédiées et importance

L'ombre ordinaire partage ses images entre tous les objets. Un objet important peut avoir la sienne, cadrée sur lui, bien
plus nette :

```cpp
heros.setShadow(Shadow::Dedicated);        // Shadow::Ordinary pour revenir
heros.setShadow(Shadow::Hero);             // ombre dédiée, sans distance à elle
caisse.setShadow(Shadow::Normal);          // ombre ordinaire, sans distance à elle
caillou.setShadow(Shadow::Minor);          // ombre ordinaire, plus d'ombre au-delà de 15 m
```

- Pour les formes et les modèles, avec l'ombre du soleil (`sunLight`). Les projecteurs gardent l'ombre ordinaire.
- Pas de limite de nombre, mais chaque ombre dédiée est une image de plus à dessiner : un avertissement est noté au-delà
  de 8. Quand la place manque (environ 12 en qualité `High`, 13 en `Medium`, 14 en `Low`, moins avec des projecteurs ombrés), les objets les plus loin de la
  caméra gardent l'ombre ordinaire (un objet qui s'approche reprend l'image du plus loin).
- `Hero`, `Normal` et `Minor` (ou `setShadowImportance(e, ShadowImportance::Hero)`) sont des raccourcis : `setShadow` ou `setShadowMaxDistance` appelés ensuite l'emportent (dans un même appel, `Minor | Dedicated` est dédiée, avec la distance de `Minor`). Il ne choisit
  pas de maillage simplifié (`setShadowLod`).
- La sphère qui cadre l'image est calculée sur l'objet au repos (agrandie de moitié pour un modèle animé) : une animation
  qui en sort voit son ombre coupée.

### Deux résolutions pour une lumière

```cpp
sol.setShadow(Shadow::Static);                              // ce qui ne bouge pas : maisons, rochers...
soleil.setShadowResolution({.fixed = 4096, .moving = 1024});
```

Le décor fixe (`Shadow::Static`) est dessiné une fois dans une image fine, gardée ; le reste est redessiné à chaque fois dans une
seconde image, plus grossière. Un point est à l'ombre si l'une des deux le dit. Sans `Static`, tout va dans l'image
grossière. `0` (ou un champ omis) : la résolution de la qualité ; `soleil.setShadowResolution(2048)` revient à une seule
image. Les tailles sont réduites, d'abord au loin, pour que tout tienne dans la réserve d'images de la qualité : en `High`,
`.fixed = 4096` donne en pratique 2048 près de la caméra et 1024 au loin. La carte lit une image d'ombre de plus par pixel.

## Son

Fichiers WAV, MP3, FLAC et OGG ; chemins relatifs comme pour les textures. Sans carte son (serveur de construction,
exécution sans fenêtre), tout marche en silence : les sons avancent au temps des images. Un programme qui produit
lui-même les échantillons (`game.mixer().render(...)`) l'annonce avec `game.setManualSoundRendering()` : aucune carte son
n'est ouverte et seuls ses appels font avancer les sons.

```cpp
playSound("saut.wav");                                   // non placé : entendu pareil partout
playSoundAt("choc.wav", positionOf(balle));              // en 3D : plus faible au loin, d'un côté ou de l'autre
Sound moteur = playSoundOn("moteur.wav", voiture, Loop); // part de l'objet et le suit
Sound musique = playMusic("theme.mp3");                  // en boucle, mix Music

musique.setVolume(0.5f);                                 // aussi pause(), resume(), stop(), playing()
musique.fadeOut(2.0f);
playSound("tir.wav", {.volume = 0.7f, .range = 40.0f});  // aussi .loop, .fadeIn, .mix, .distance
```

Un `Sound` peut être gardé ou ignoré ; une fois fini, ses appels ne font rien ; `playing()` dit s'il est en cours (ou en
pause). Un fichier qui existe mais ne se lit pas
arrête le jeu avec son nom ; un fichier absent (qui n'est pas non plus le nom d'un son déclaré) est signalé une fois dans le
journal, rien n'est joué. `.distance` (2 m par défaut) est la distance jusqu'à laquelle un son placé garde son volume, qui est ensuite divisé
par deux à chaque doublement ; au-delà de `.range`, il est muet (0 : pas de limite).

### Fin d'un son

`onEnd` donne le code à lancer quand le son a été joué jusqu'au bout tout seul. Un son arrêté (`stop`, `fadeOut`,
`stopSounds`, coupé par le `maxVoices` d'un son déclaré ou par `AfterDestroy`) ne le lance pas, et un son en boucle ne finit
jamais tout seul. La seconde forme est appelée à chaque fin, avec la raison :

```cpp
playSound("porte.wav").onEnd([this] { playSound("verrou.wav"); });
musique.onEnd([this](SoundEnd raison) { if (raison == SoundEnd::Stopped) { /* arrêtée par le jeu */ } });
```

Le code tourne sur le fil principal, après `update` de la scène et des moniteurs (avant le dessin), à la première image qui
voit le son fini : au plus une image après son dernier échantillon. Il peut tout ce que peut `update`. Un second `onEnd`
remplace le premier ; sur un `Sound` vide ou déjà vu fini, rien. Il est **oublié** sans être lancé au changement de scène (tous
les sons s'arrêtent alors, ceux des moniteurs aussi), au rechargement des scènes (relancez-le dans `reloaded()`) et à
`detach` : il ne tourne jamais après la destruction de la scène qui l'a posé.

Une musique à intervalles aléatoires, avec [`random`](#nombres-au-hasard) et [`after`](#attendre-dans-le-jeu) :

```cpp
struct Niveau : Scene
{
    void start() override { lancerMusique(); }
    void lancerMusique()
    {
        playMusic("sons/theme.ogg", {.loop = false}).onEnd([this] {
            after(random(20.0f, 60.0f), [this] { lancerMusique(); });   // 20 à 60 s de silence, puis de nouveau
        });
    }
};
```

Elle s'arrête avec la scène, comme tout son. Pour une musique de **toute la partie**, mettez-la dans un `Monitor` (que l'on ne
quitte jamais, et dont les attentes d'`after` continuent) ; comme un changement de scène arrête aussi ses sons et oublie
leurs `onEnd`, le moniteur regarde plutôt, à chaque image, si la musique joue encore :

```cpp
struct Musique : Monitor
{
    Sound morceau;
    bool attente = false;
    void update(float) override
    {
        if (morceau.playing() || attente)
            return;
        attente = true;
        after(random(20.0f, 60.0f), [this] { attente = false; morceau = playMusic("sons/theme.ogg", {.loop = false}); });
    }
    void reloaded() override { attente = false; } // si `attente` est gardée (OROSMO_KEEP) : l'attente, elle, est oubliée
};
```

Un `Service` ne convient pas : il n'a pas le droit de jouer un son (il tourne sur son propre fil).

### Sons déclarés

Comme les actions, une scène (ou un `Monitor`) peut déclarer ses sons par un nom, avec leurs réglages, puis les jouer par ce
nom, avec les mêmes appels qu'un fichier. C'est utile pour un son joué souvent : ses règles évitent qu'il devienne inaudible quand il est lancé beaucoup de fois en
même temps.

```cpp
struct Niveau : Scene
{
    static void sounds(Sounds &s)
    {
        s.add("rebond", "sons/rebond.ogg", {.volume = 0.6f, .cooldown = 0.05f, .radius = 1.0f, .maxVoices = 8, .maxPerCooldown = 3});
        s.add("alarme", "sons/alarme.wav", {.loop = true, .maxVoices = 1, .whenFull = WhenFull::Refuse});
    }

    void update(float) override
    {
        playSound("alarme");                      // non placé
        playSoundAt("rebond", positionOf(balle)); // placé
        playSoundOn("rebond", caisse);            // part de l'objet et le suit
        playSoundAt("rebond", ici, {.volume = 0.3f}); // plus bas ; le reste et les règles comme déclarés
        const SoundStats n = soundStats("rebond"); // played, tooSoon, tooMany, cut, ignored()
    }
};
```

`playSound("x")` cherche d'abord un son déclaré nommé `x` (de la scène, puis commun) ; sinon, `x` est un fichier. Des options
données avec un nom déclaré remplacent, champ par champ, celles de la déclaration (un champ laissé à sa valeur par défaut ne
remplace rien).

- **Anti-répétition** : un son lancé moins de `cooldown` secondes après `maxPerCooldown` de ses lancements acceptés (1 par
  défaut), chacun à moins de `radius` mètres de lui, est ignoré (`radius` à 0 : où qu'il soit ; un son non placé est proche de
  tous). Avec `.maxPerCooldown = 3`, dix balles qui rebondissent au même endroit dans la même image en font entendre trois ;
  espacés de plus de `cooldown`, tous les lancements sont entendus. Le temps est celui **du
  jeu** (les pas de la physique, plus la part du pas suivant dans `update`), pas celui de l'horloge : un jeu ralenti ou mis en
  pause joue ses sons à son rythme. Les lancements ignorés ne comptent pas comme « derniers lancements ».
- **Voix** : `maxVoices` sons de ce nom au plus en même temps (0 : sans limite). Plein : `WhenFull::StopOldest` (défaut)
  coupe le plus ancien (fondu de 10 ms) et joue le nouveau, `WhenFull::Refuse` ignore le nouveau.
- **Fichiers lus au démarrage** de la scène (ceux de `game.sounds()` et des `Monitor` au démarrage du jeu) : un fichier absent
  arrête le jeu tout de suite, avec le nom du son et du fichier, et non au premier lancement.
- **Ni nom déclaré ni fichier** : un message (une fois par nom), rien n'est joué, le jeu continue.
- **Sons communs** : `game.sounds().add(...)` dans `main` ; un son de la scène du même nom le masque. Les comptes
  (`soundStats`) d'une scène repartent de zéro à chaque entrée ; ceux des sons communs et d'un `Monitor` valent pour tout le jeu.
- Mêmes règles que `playSound` : depuis le fil principal (`update`, `fixedUpdate`, `start`) ; un changement de scène arrête
  tout. Un fichier donné directement (`playSound("sons/x.ogg")`, `playMusic`) se joue sans règle. `play(objet, "clip")` est
  l'animation d'un modèle.

### Volumes et catégories

```cpp
game.setVolume(Mix::Master, 0.8f);                       // Master, Music, Effects, Voice (ou setVolume dans une scène)
createSoundCategory("pas", Mix::Effects);                // une catégorie, avec son volume
playSound("pas.wav", {.category = "pas"});
setVolume("pas", 0.5f);

for (Sound &s : playingSounds()) { }                     // aussi playingSounds("pas"), (Mix::Music), playingSoundsOf(voiture)
stopSounds("pas");                                       // aussi pauseSounds, resumeSounds : tout, catégorie ou mix
pauseSoundsOf(voiture);                                  // aussi resumeSoundsOf, stopSoundsOf
setSoundsVolumeOf(voiture, 0.3f);                        // ses sons, présents et à venir
```

Les volumes et les catégories sont ceux du jeu : ils restent d'une scène à l'autre. **Un changement de scène arrête tous
les sons**, ceux des `Monitor` compris.

### Auditeur

La caméra par défaut. `setListener(position, direction)` le place ailleurs (jusqu'à la fin de la scène),
`listenWithCamera()` revient à la caméra.

### Obstacles

Un obstacle déclaré arrête et étouffe le son qui doit le traverser. Il n'y a pas d'échos. Les autres objets ne comptent
pas.

```cpp
setAcoustic(mur, Acoustic::Concrete);                    // Concrete, Wood, Glass, Cloth
setAcoustic(porte, {.transmission = 0.4f, .muffle = 0.6f}); // part qui traverse ; part des aigus retirée
setAcousticShape(statue, AcousticShape::Sphere);         // Box par défaut, à la taille de l'objet
setAcousticShape(statue, mesh("statue_simple.glb"));     // ou les triangles d'un maillage simple
removeAcoustic(porte);
```

Le calcul (quelques rayons de la source vers l'auditeur) est fait sur un fil à part, 30 fois par seconde au plus, à partir
d'une copie des positions. L'objet qui émet un son ne l'étouffe pas.

### Objet détruit

Par défaut, les sons d'un objet détruit continuent à sa dernière place, sans limite. Cela se règle pour le jeu, par objet
ou par son ; le plus précis l'emporte.

```cpp
game.setSoundsAfterDestroy({.keep = true, .maxSeconds = 0.0f});  // 0 : sans limite
setSoundsAfterDestroy(voiture, {.keep = false});
playSoundOn("klaxon.wav", voiture, {.afterDestroy = {{.keep = true, .maxSeconds = 2.0f}}});
```

## Lissage

Ce que `fixedUpdate` déplace est affiché entre son ancienne et sa nouvelle place : le mouvement reste fluide sur un écran
plus rapide que la physique. `update` et l'écran voient cette place intermédiaire, `fixedUpdate` toujours la place exacte :
les règles du jeu vont donc dans `fixedUpdate`. ce que `update` écrit par `setPosition`, `setScale` ou `setRotation` reste, même égal à ce qui est
affiché. `teleport(objet, place)` déplace sans glissement ;
`game.setSmoothing(false)` désactive le lissage (avec lui, l'affichage a au plus un pas de physique de retard).

`destroy(objet)` détruit aussi ce qui lui est rattaché (`app().world().setParent`) et libère leurs modèles, niveaux,
textures et réglages ; leurs sons suivent la règle des objets détruits.

## Taille, rotation, visibilité

Comme la position, chaque valeur se lit et se change :

```cpp
scale(caisse).y = 2.0;            // ou setScale(caisse, 2.0f) ; scaleOf(caisse) pour lire
setRotation(caisse, {0, 45, 0});  // degrés ; rotate(caisse, {0, 10, 0}) tourne davantage ; rotationOf(caisse)
setVisible(caisse, false);        // plus dessinée ni ombre ; visibleOf(caisse)
```

Chaînés sur l'objet : `caisse.setScale(2.0f).setRotation({0, 45, 0}).setVisible(false)` ; lus : `caisse.scale()`, `caisse.visible()`.

La rotation lue peut s'écrire autrement que celle donnée (plusieurs triplets d'angles décrivent la même).

## Garder un objet sans effet : `setActive`

Un boss est chargé avec la scène mais n'entre en jeu que plus tard ; vaincu, il pourra revenir. Le détruire puis le refaire
coûte une lecture et perd ses réglages : `setActive(false)` le garde en mémoire, **invisible et sans effet**.

```cpp
struct Arene : Scene
{
    Entity boss{};
    void start() override
    {
        boss = model("boss.glb", {.position = {0, 0, -30}}).setName("boss").setActive(false);   // là, mais pas encore
        play(boss, "rugir").loop();              // demandé maintenant : l'animation attend, figée
        playSoundOn("souffle.ogg", boss, Loop);  // le son aussi attend, en pause
    }
    void update(float) override
    {
        if (!boss.active() && joueurEntreDansLArene())
            boss.setActive(true);                // il apparaît, souffle et rugit, là où il était
        if (boss.active() && vieDuBoss <= 0)
            boss.setActive(false);               // vaincu : gardé pour plus tard, rien n'est relu
    }
};
```

Ce que fait « inactif » :

- caché, **sans ombre** (la même image que `setVisible(false)`) ;
- **ses sons en pause** ; un son lancé sur lui pendant ce temps (`playSoundOn`) attend aussi, en pause ; `pauseSounds()` puis
  `resumeSounds()` (un menu de pause) ne les relance pas ;
- il n'est **plus un obstacle** pour le son (`setAcoustic`) ;
- son **animation est figée** au temps où elle était.

Ce qui est gardé : sa place, ses réglages (ombre, niveaux de détail, groupe, obstacle...), son nom. Il reste listé par
`objects()` (`ObjectInfo::active`) et trouvé par `find` ; F12 le marque « inactive » (console `objects`, onglet Entities).
`setActive(true)` le reprend là où il était : les sons repartent (sauf ceux que le jeu avait mis en pause lui-même),
l'animation repart du même temps.

- `setVisible` reste à part : il cache seulement. Les deux se lisent séparément (`visible()`, `active()`) ; l'objet est dessiné
  s'il est visible **et** actif. Un `setVisible(true)` demandé pendant qu'il est inactif se voit à son retour.
- Votre propre code n'est pas arrêté : un `fixedUpdate` qui déplace le boss le déplace encore (`if (!boss.active()) return;`).
  L'API simple n'a pas de physique ni de collision à elle : rien d'autre à couper.
- Un groupe : `arene.setActive(false)` pour tous ses membres, sauf ceux qui ont choisi eux-mêmes (comme `setVisible`) ;
  `inherit(GroupSetting::Active)` rend le choix au groupe. Un objet ajouté ensuite le prend.
- Une lumière aussi (API-40) : inactive, elle n'éclaire plus et ne projette plus d'ombre (aucune image d'ombre, aucune place
  dans l'atlas), et garde tous ses réglages ; `setActive(true)` la rallume telle qu'elle était. Un groupe éteint ses lumières
  avec le reste.
- Dans `desyncStart`, sur un objet pas encore arrivé : gardé et fait à son arrivée ; `active()` dit déjà ce qu'il sera.

## Projecteurs, lueur et bloom (API-40)

```cpp
Entity lampe;   // membre de la scène

void start() override
{
    // Un cône de lumière : position, direction, demi-ouverture (degrés), couleur, force, portée.
    lampe = spotLight({0, 4, 0}, {0, -1, 0}, 25.0f, Color::yellow, 2.0f, 12.0f).setSpotSoftness(0.4f);
    cube({.position = {2, 0.5f, 0}, .glow = {Color::orange, 3.0f}});   // une forme qui luit
    model("lanterne.glb");                                            // l'émission du glTF luit sans rien appeler
}
void update(float) override
{
    if (keyPressed(Key::L))
        lampe.setActive(!lampe.active());                             // l'interrupteur
}
```

- `spotLight` : `angleDegrees` est la **demi-ouverture**, de l'axe au bord (30 par défaut) ; `setSpotAngle` la change,
  `setSpotSoftness` adoucit le bord (0 net, 1 fondu depuis l'axe, 0,2 par défaut). Avec `game.enableShadows()`, il projette
  une ombre comme le soleil (`setShadow`, `setShadowResolution`, `setShadowPriority`), jusqu'à 85°.
- `setGlow(couleur, force)` : l'objet luit. Une forme luit par-dessus sa couleur (dessinée seule tant qu'elle luit) ; un modèle
  : la lueur **remplace** celle de ses matériaux (`setGlow(Color::black, 0)` éteint une lanterne), `removeGlow()` la rend. Ce
  qui luit n'éclaire pas les autres objets (il faudrait l'éclairage global) : posez une `pointLight` à côté si besoin.
- Bloom (le halo autour de ce qui luit) : `game.setBloom(Bloom::Auto)` par défaut, seulement quand quelque chose de visible
  luit ; une scène où rien ne luit donne exactement la même image qu'avec `Bloom::Off`. `Bloom::On` : toujours.

## Textures et modèles 3D

```cpp
cube({.position = {0, 1, 0}, .texture = "caisse.png"});          // PNG, JPEG ou KTX2 ; `color` la teinte
const Entity heros = model("heros.glb", {.position = {2, 0, 0}}); // glTF, avec ses textures et animations
play(heros, "marche").loop();                                     // en boucle ; play(heros, "saut") : une fois
for (const std::string &nom : animations(heros)) { }
```

Les chemins relatifs sont cherchés depuis le programme, puis dans ses ressources.

## Animer un modèle

`play(modèle, "clip")` joue un clip du fichier glTF **une fois**, à la place de tout ce que joue le modèle ; à la fin, sa
dernière pose est tenue. Le troisième argument est un **fondu** en secondes depuis ce qui était montré (0 : coupe nette). Ce que
rend `play` se règle par appels **chaînés**, comme une [`Entity`](#objets-chaînés--entity) : `.loop()` pour boucler,
`.speed(x)` pour la vitesse, `.onEnd(code)` pour la suite. Oro qui marche, s'arrête, salue et repart :

```cpp
struct Promenade : Scene
{
    Entity oro{};
    void start() override
    {
        sunLight({-0.5f, -0.8f, -0.4f});
        oro = model("oro.glb");
        play(oro, "marche").loop();                         // en boucle
    }
    void update(float) override
    {
        if (keyPressed(Key::Space) && animation(oro) == "marche")
            arreterEtSaluer();
    }
    void arreterEtSaluer()
    {
        play(oro, "repos", 0.3f).loop();                    // fondu de 0,3 s de la marche au repos
        after(1.0f, [this] {
            play(oro, "salut", 0.2f).onEnd([this] {         // une fois, puis...
                play(oro, "marche", 0.4f).loop();           // ...il repart
            });
        });
    }
};
```

- **Fin** : `onEnd` est appelé une fois quand un clip joué une fois arrive au bout tout seul, sur le fil principal, après
  `update` (au plus une image après la fin). Jamais pour un clip en boucle, ni pour un clip arrêté ou remplacé par un autre
  `play`. La seconde forme, `onEnd([this](AnimationEnd raison) { ... })`, est appelée à chaque fin avec `Finished` ou `Stopped`.
  Comme pour les sons, l'`onEnd` est **oublié** au changement de scène, au rechargement des scènes (reposez-le dans
  `reloaded()`) et à `detach`.
- **Arrêt** : `stopAnimation(oro, "salut", 0.3f)` arrête le clip **par son nom**, où qu'il joue (sinon rien, et
  une ligne dans le journal en debug) ; `stopAnimations(oro, 0.3f)` arrête tout ce qui joue. Le modèle revient à sa **pose de repos**
  (celle de son fichier), ou à son [animation par défaut](#animation-par-défaut), tout de suite ou par un fondu de la durée donnée.
- **État** : `animation(oro)` est le clip joué (vide : aucun ; un clip joué une fois et fini reste le clip joué),
  `animationTime(oro)` son temps en secondes ; `pauseAnimation(oro)` / `resumeAnimation(oro)` / `animationPaused(oro)`. Un
  nouveau `play` lève la pause.
- **Chaîne** : les réglages s'appliquent ensemble, dans l'image du `play`, quel que soit leur ordre. Une poignée gardée
  (`Animation salut = play(...)`) change encore `loop` et `speed` plus tard, tant qu'aucun autre `play` ne l'a remplacée.
  `if (!play(oro, "salut"))` : le modèle n'a pas ce clip (message).
- Les [niveaux de détail](#détail-selon-la-distance) jouent le clip du même nom, en phase : un fondu continue d'un niveau à
  l'autre et la fin n'est dite qu'une fois. Un modèle demandé dans `desyncStart` reçoit son `play` et ses réglages à son
  arrivée.

### Animation par défaut

Un modèle peut avoir une **animation par défaut** : celle qu'il joue quand rien d'autre ne joue, toujours en boucle (la couche
0). Un `play` la met en **pause** ; quand il finit, ou qu'on l'arrête, elle **reprend là où elle s'était arrêtée**, avec le
fondu du `play` :

```cpp
setDefaultAnimation(oro, "respire", 0.3f); // en boucle, fondu d'entrée de 0,3 s
play(oro, "salut", 0.2f);                  // « respire » se met en pause (fondu 0,2 s)...
                                           // ...et reprend toute seule à la fin de « salut » (fondu 0,2 s)
play(oro, "danse").loop();                 // ne finit jamais : « respire » reste en pause jusqu'à un arrêt
stopAnimations(oro);                       // arrête tout sauf l'animation par défaut, qui reprend
setDefaultAnimation(oro, "");              // la retire (stopAnimation(oro, "respire") aussi)
```

- `playOn` et `playOver` restent par-dessus : lancés pendant un `play`, ils continuent sur l'animation par défaut quand il finit.
- Dans le fichier `*.object.json` du modèle : `"defaultAnimation": "respire"` (et, si l'on veut, `"defaultAnimationFade": 0.3`).
- **Sans animation par défaut**, la fin d'un `play` joué une fois garde sa **dernière pose**. Pour revenir à la pose de repos
  (avec le fondu du `play`), dites-le **une fois** pour l'objet : `oro.setAnimationEndPose(AnimationEndPose::RestPose)`, pour un
  groupe (`decor.setAnimationEndPose(...)`) ou dans son fichier (`"animationEndPose": "rest"` ; `"hold"` : la dernière pose).

### Jouer tant qu'une condition est vraie

`playWhile` joue un clip en boucle **tant qu'une condition est vraie**, et l'arrête quand elle redevient fausse (l'animation
par défaut reprend) :

```cpp
playWhile(oro, "court", [this] { return vitesse > 10; }, 0.2f).priority(1);
playWhile(oro, "marche", [this] { return vitesse > 1; }, 0.2f);
```

- Les conditions sont demandées à chaque image, après `update`. Parmi celles qui sont vraies, la **plus haute priorité** gagne
  (`.priority(n)`, 0 par défaut ; à égalité, la première déclarée). Passer de « marche » à « court » fait un fondu direct.
- Un `play` l'emporte tant qu'il joue ; à sa fin, les conditions sont redemandées avant de revenir à l'animation par défaut.
- Ce que rend `playWhile` (`PlayRule`) se garde : `.priority(5)` ou `.speed(2)` plus tard, `stop()` pour retirer la règle,
  `playing()` pour savoir si son clip joue. Les règles partent avec l'objet, avec la scène, et au rechargement des scènes
  (redonnez-les dans `reloaded()`) ; un objet inactif ou en pause n'est pas regardé.

### Plusieurs animations à la fois

Un modèle joue une animation par **couche** : 0 l'animation par défaut, 1 `play` (tout le corps), 2 et plus les clips posés
**par-dessus**, sur la plus petite couche libre. `play` arrête tout ce qui est par-dessus :

```cpp
play(oro, "marche", 0.2f).loop();                  // tout le corps
playOn(oro, "salut", 0.2f);                        // seulement les os que « salut » anime : il salue en marchant
playOn(oro, "salut").bones({"epaule_d"});          // seulement l'épaule droite et ce qui est dessous
playOver(oro, "respire", 0.5f).loop();             // ajouté par-dessus, à moitié (le 3e argument est le poids)
play(oro, "course", 0.2f).loop().keep("respire");  // tout le corps, et tout s'arrête sauf « respire »
play(oro, "nage").layer(2);                        // ne remplace que la couche 2
stopAnimation(oro, "respire", 0.3f);               // par son nom, sur la couche où il joue
stopAnimations(oro);                               // tout
```

- `playOn` et `playOver` montent en fondu du temps donné ; joués une fois, ils redescendent à la fin dans le même temps et leur
  couche redevient libre (`onEnd` est appelé). Dans une couche, un nouveau clip monte pendant que l'ancien descend : pas de saut.
- `.layer(n)` choisit la couche (1 ou plus pour `play`, 2 ou plus pour `playOn` et `playOver`) ; `animation(oro, 2)` dit ce
  que joue la couche 2, `animation(oro, 0)` l'animation par défaut, et `animation(oro)` ce que montre tout le corps (le clip de
  `play`, sinon l'animation par défaut).
- Un os que le modèle n'a pas (`.bones({"queue"})`) défait la lecture : `if (!playOn(oro, "salut").bones({"queue"}))` est vrai,
  avec un message.

**Changement de l'API-41** : les numéros des couches ont bougé (avant : 0 pour `play`, couches libres à partir de 1) ;
`play(...).layer(0)` est refusé.

**Changement depuis l'API-39** : `play(modèle, "clip")` bouclait ; il joue maintenant une fois. Écrivez
`play(modèle, "clip").loop()` pour une boucle, et `play(modèle, "clip").loop().speed(0.5f)` à la place de l'ancienne forme
`play(modèle, "clip", true, 0.5f)`, retirée.

## Objets et groupes décrits par des fichiers

Un objet peut se décrire dans un fichier du dossier `assets/` du projet : maillage ou forme, texture, niveaux de détail et
ombres. Le jeu le crée par son **nom** (le chemin dans `assets/`, sans extension), en un seul appel :

```cpp
Entity rocher = object("props/rocher", {.position = {4, 0, -3}});   // assets/props/rocher.object.json
Group rochers = loadGroup("rochers");                                // assets/rochers.group.json, à l'emplacement du fichier
Group ailleurs = loadGroup("rochers", {.position = Vec3{0, 0, -20}}); // le code l'emporte sur le fichier, champ par champ
rochers.setPosition({-4, 0, -10});                                   // le groupe se déplace d'un bloc
decor.object("props/borne", {.position = {1, 0, 0}});                // un objet de fichier dans un groupe du code
```

- **Debug et dev** : le jeu lit les JSON tels quels (on les modifie, on relance). **Version finale** (`make release`) : les
  fichiers `.asset` compilés, rangés de la même façon à côté du programme (`bin/release/assets/props/rocher.asset`). Le code ne
  change pas. `game.setAssetFiles(AssetFiles::Sources)` ou `Compiled` force un mode ; `game.setAssetDirectory("...")` un dossier.
- **Dossier** : en version finale, `assets/` à côté du programme ; en debug et dev, `assets/` du projet (le programme est dans
  `bin/debug/`), sinon `assets/` du dossier où l'on lance le jeu. `game.assetDirectory()` le dit.
- Ce que le fichier de l'objet règle (ombre, distance, niveaux...) est **son choix** : il l'emporte sur un groupe, comme
  `setShadow` écrit dans le code. Les `defaults` d'un fichier de groupe deviennent les **réglages du `Group`** rendu ; un objet qui
  écrit lui-même la valeur la garde. `objet.inherit()` lui rend celles du groupe.
- Chaque objet d'un groupe est placé, tourné et mis à l'échelle **relativement au groupe**, qui est à (0, 0, 0) si ni le fichier
  ni le code ne le placent.
- `rocher.scale()` rend l'échelle du fichier (multipliée par celle de `ModelDesc`), même pour une forme.
- Fichier absent, JSON invalide, version trop récente, `.asset` non compilé : poignée vide, message qui nomme le fichier et le
  dossier (« lancez `orosmo build-assets` » pour un `.asset`), et le jeu s'arrête, comme pour `model("x.glb")`.

Le format des fichiers et leur compilation : [Objets et groupes en fichiers](/guides/contenus/objets-et-groupes/).

## Détail selon la distance

Loin de la caméra, un maillage plus simple suffit. Chaque niveau donne un maillage et la distance (en mètres) à partir de
laquelle il remplace le précédent ; les distances vont croissant.

```cpp
heros.setLod({{mesh("heros_moyen.glb"), 20.0f}, {mesh("heros_loin.glb"), 60.0f}}); // ce qui est dessiné
heros.setShadowLod({{mesh("heros_ombre.glb"), 10.0f}});                            // ce qui projette l'ombre
caisse.setShadowLod({{mesh("caisse_ombre.glb"), 15.0f}});                          // aussi pour une forme
heros.setLod({});                                                                  // retire les niveaux
```

- `setLod` concerne les modèles (`model()`) ; `setShadowLod` les modèles et les formes, avec `enableShadows()`. Les deux
  sont indépendants. `Scene::setLod` et `Scene::setShadowLod` rendent `false` (avec un message) si la demande est refusée ; chaînés sur l'objet, ils l'écrivent seulement.
- Le niveau est posé à la place, à la rotation et à l'échelle de l'objet. Pour une forme, il doit donc avoir la taille de
  `Shape::size`.
- Un niveau joue les animations qui portent le même nom que celles de l'objet ; sans l'animation demandée, il reste au
  repos.
- `mesh(...)` prend un fichier glTF ou un modèle construit par le programme (`orosmo::assets::Model`).
- Une forme (`cube`, `sphere`, `plane`) n'a pas de niveaux pour l'image (`setLod` refuse) : pour avoir un maillage plus simple au
  loin, créez-la en `model(...)`. Son ombre, elle, peut avoir ses niveaux (`setShadowLod`).
- Pas de fichier à télécharger : l'exemple complet (`scenes/balle.hpp`, `sphereModel`) fabrique des sphères de plus en plus
  grossières avec `MeshBuilder::addSphere` et les range dans un `orosmo::assets::Model` ; un groupe donne les mêmes niveaux à
  toutes les bornes :

```cpp
Group bornes = group("bornes");
bornes.setLod({{mesh(sphereModel(Color::red, 8, 12)), 12.0f}, {mesh(sphereModel(Color::red, 4, 6)), 25.0f}})
      .setShadowLod({{mesh(sphereModel(Color::red, 4, 6)), 10.0f}});
bornes.model(sphereModel(Color::red, 24, 48), {.position = {0, 0.5f, -10}});   // fin de près, grossier au loin
balle.setShadowLod({{mesh(sphereModel(Color::white, 6, 8)), 20.0f}});          // une forme : seulement son ombre
```
- Chaque objet charge ses propres niveaux : les demander au démarrage de la scène, pas à chaque image.

## Rythme de la physique

60 pas par seconde par défaut. `game.setPhysicsRate(120)` change le rythme de toutes les scènes ; `setPhysicsRate(200)` dans
une scène ne vaut que pour elle. Une partie qui change de rythme ne peut pas être rejouée à l'identique.

Une image joue au plus `max(8, rythme / 10)` pas (100 ms de physique) ; au-delà, les pas dus sont **abandonnés** : le jeu
ralentit au lieu de se figer. `physicsStats()` dit si la physique suit, pour savoir si un ralentissement vient d'elle ou de
l'affichage :

```cpp
const PhysicsStats p = physicsStats();
// p.rate : pas par seconde demandés ; p.stepsPerSecond : joués (sur la dernière seconde du jeu)
// p.stepMilliseconds, p.stepMaxMilliseconds : durée moyenne et maximale d'un pas (fixedUpdate de la scène et des Monitor)
// p.stepsPerFrame, p.stepsLastFrame ; p.physicsMilliseconds : tous les pas de la dernière image (systèmes du moteur compris)
// p.droppedSteps : pas abandonnés depuis le début ; p.lagMilliseconds : temps dû, pas encore joué (moins d'un pas)
const FrameStats f = frameStats();  // f.updateMilliseconds, f.drawMilliseconds : update, puis interface, dessin et attente de l'écran
```

`stepsPerSecond` sous `rate` ou des pas abandonnés : la physique ne suit pas (un pas trop long, ou des images trop longues).
Sinon, comparez `update` et l'affichage ; avec la synchronisation verticale, l'attente de l'écran compte dans l'affichage.
L'exemple complet l'affiche dans son `Monitor` (`compteur.hpp`).

## Interface

Avec une vue [`.cui`](/guides/interface/langage-cui/) : `showView(cui::HudView{.state = &state})` pour un affichage en jeu,
`showMenu(...)` pour un menu que la manette parcourt (croix ou stick, A, B). `hideView()` la retire.

## Calcul sur le GPU

`compute("shaders/erosion.comp")` charge un compute shader des assets ; `gpuBuffer<T>(n)` et `gpuImage(l, h, format)` créent
des tampons et des images qui restent sur le GPU ; `bind`, `set("nom", valeur)` et `run` / `runOver` le lancent, dans l'ordre
des appels ; `swap(a, b)` fait le ping-pong ; `read` rend les valeurs au CPU quelques images plus tard sans attendre. Le résultat
s'affiche sans repasser par le CPU : `cube({.image = couleurs})`, `heightPlane(hauteurs)`, `addEffect("shaders/contour.comp")`.
Tout, avec l'exemple d'une érosion de terrain : [Calcul sur le GPU](/guides/application/calcul-gpu/).

## Couleur au hasard et mesure des images

`Color::random()` rend une couleur vive différente à chaque appel ; la suite est la même d'un lancement à l'autre, sauf
`game.setRandomSeed(n)`. `frameStats()` donne les images par seconde (instantané, moyenne, minimum, maximum), la durée d'une
image et le « 1 % lent ». Sans fenêtre, ces valeurs sont nulles (sauf le 1 % lent et les durées d'`update` et de l'affichage).
La physique : `physicsStats()`, plus haut.

## Nombres au hasard

```cpp
int de = random(1, 6);                   // entier : de 1 à 6, les deux compris
float attente = random(20.0f, 60.0f);    // réel : de 20 compris à 60 exclu
double x = random(-1.0, 1.0);
```

Fonctions libres de `oro`, utilisables partout (scène, moniteur, service, `main`, depuis n'importe quel fil). Les deux bornes
ont le même type (`random(0.0f, 1.0f)`, pas `random(0, 1.0f)`) ; inversées, elles sont échangées ; `random(a, a)` rend `a`.
Le générateur est celui de `Color::random()` : **la même suite à chaque partie**, sur toutes les plateformes, sauf
`game.setRandomSeed(n)` dans `main` (la conversion est propre au moteur : pas de `std::uniform_int_distribution`, dont le
résultat change d'une bibliothèque standard à l'autre). Chaque appel prend un tirage ; plusieurs fils qui tirent en même temps
se partagent la suite dans l'ordre où ils arrivent (l'ordre, lui, n'est plus fixé). Le rechargement des scènes ne la remet pas
à zéro : elle continue.

### Une suite à soi : `Random`

Une seule suite pour tout le jeu se décale dès qu'on tire un nombre de plus quelque part : le niveau généré change parce que le
butin a tiré une fois de plus. Pour des suites qui ne se gênent pas, un objet `Random` par usage, chacun avec sa graine :

```cpp
Random niveau(graine);                    // la même carte pour la même graine, quoi que tirent les autres
Random butin(1234);
int salles = niveau.random(5, 9);         // mêmes formes, mêmes bornes que random(min, max)
float pieces = butin.random(10.0f, 20.0f);
Color teinte = niveau.color();            // le tirage de Color::random()
```

`Random(graine)` donne exactement les nombres de la suite partagée après `game.setRandomSeed(graine)`, sur toutes les
plateformes ; ses tirages ne décalent ni la suite partagée ni les autres objets. Fait sans graine (`Random r;`), il prend un
tirage de la suite partagée comme graine : deux objets ainsi faits diffèrent, et tout reste le même d'une partie à l'autre
(la suite partagée avance d'un tirage). C'est une valeur : copiée, elle continue de la même façon. **Pas de verrou** : un objet
utilisé par plusieurs fils à la fois demande un verrou à vous (ou un objet par fil).

## Attendre dans le jeu

```cpp
after(2.0f, [this] { changeScene("menu"); });   // une fois, dans 2 s de jeu, sur le fil principal
```

Contrairement à `every` (un fil à part, au temps de l'horloge, qui n'a pas droit au moteur), le code d'`after` tourne sur le
fil principal et peut tout faire (objets, sons, `changeScene`). Le temps est celui du jeu : les pas de la physique. Il tourne
à la fin du premier pas qui atteint son heure, après `fixedUpdate` de la scène et des moniteurs : précis à un pas près
(1/60 s par défaut), le même à chaque partie quel que soit le nombre d'images par seconde. Depuis `start` ou `update`,
`after(0, ...)` attend le pas suivant ; depuis `fixedUpdate`, il tourne à la fin de ce pas. Les attentes d'une scène sont
**oubliées** quand on la quitte, et au rechargement des scènes (relancez-les dans `reloaded()`) ; celles d'un moniteur
continuent d'une scène à l'autre. Pour l'annuler avant, gardez son [`Timer`](#arrêter-une-attente-ou-une-répétition).

```cpp
repeat(5.0f, [this] { if (vagues) lancerVague(); });   // toutes les 5 s de jeu, sur le fil principal
```

`repeat` est le pendant répété d'`after`, avec ses règles : fil principal, fin du pas, temps du jeu, même vie (oublié quand
la scène est quittée et au rechargement, ceux d'un moniteur continuent). La première fois `seconds` après l'appel, puis toutes
les `seconds` sur une grille fixe, sans dérive : `repeat(0.25f, ...)` tourne aux pas 15, 30, 45, 60 à 60 pas par seconde. Avec
les attentes d'`after` dues au même pas : par heure prévue, puis dans l'ordre des appels. Un temps plus court qu'un pas (ou 0)
tourne **une fois par pas**, sans rattraper les heures manquées. Pour l'arrêter, gardez son `Timer` (ci-dessous).

### Arrêter une attente ou une répétition

`after`, `repeat` et `every` rendent un `Timer`. Le garder n'est pas obligatoire (`after(1.0f, ...);` reste juste, sans
avertissement) ; gardé, il arrête la minuterie :

```cpp
Timer vagues;                                                    // membre de la scène

void start() override { vagues = repeat(5.0f, [this] { lancerVague(); }); }
void update(float) override
{
    if (bossVaincu)
        vagues.stop();                                           // plus aucune vague ; rien d'autre à faire
}
```

Après `stop()`, **aucun appel ne commence** ; un appel déjà en cours finit normalement. `done()` dit que plus rien ne viendra
(l'attente a tourné, a été arrêtée, ou sa scène est partie), `stopped()` que `stop()` a été demandé, et `if (vagues)` qu'elle
peut encore tourner. `stop()` est sans danger à tout moment : après la fin, après le départ de la scène, depuis n'importe quel
fil, et depuis le code de la minuterie elle-même (`repeat` ne revient plus ensuite). Un `Timer` vide (`Timer t;`) est fini.

Pour `every`, qui tourne sur son fil, le membre `Timer` n'est écrit qu'après le retour d'`every` : le code du fil ne doit pas le
lire. Il reçoit plutôt sa propre poignée (la même forme existe pour `repeat`) :

```cpp
every(0.5f, [this](const Timer &self) {
    if (++bips == 10)
        self.stop();                                             // le dixième bip est le dernier
});
```

`stop()` d'un `every` n'attend pas l'appel en cours (il ne fige pas l'image) : `done()` devient vrai quand cet appel est fini.
Au rechargement des scènes, les minuteries sont oubliées (comme avant) : un `Timer` gardé ailleurs, par exemple dans `data<T>()`,
est alors fini, et `reloaded()` les relance.

## Fils d'une scène

```cpp
every(1.0f, [this] { ++secondes; });                 // répété, toutes les secondes de l'horloge, sur son propre fil
startThread([this](const StopSignal &signal) {       // une fois ; à vous de regarder `signal`
    while (signal.wait(0.1f)) { /* ... */ }
});
```

Ils sont arrêtés et attendus avant `stop()`. Un fil n'appelle **jamais** le moteur (objets, entrées, `changeScene`, `data`) :
il écrit des `std::atomic`, ou utilise `publish` / `read`.
Pour un calcul ou un chargement dont le résultat devient des objets, `background(...).then(...)` fait le travail sur un fil et la
suite sur le fil principal (voir [Charger et calculer en arrière-plan depuis `update`](#charger-et-calculer-en-arrière-plan-depuis-update)).

## Lire et déplacer depuis plusieurs fils

`position(objet)` donne accès à la position (et note que l'objet a bougé), `positionOf(objet)` en rend une copie sans rien
noter, `setPosition(objet, p)` le place et le recalcule tout de suite. (Si un objet auquel il est attaché attend encore son recalcul, il sera refait avec lui.) Dans une boucle parallèle que l'image attend
(`parallelFor` dans `update` ou `fixedUpdate`), `position` et `setPosition` peuvent servir à plusieurs fils pour des objets
**différents** (ni parent ni enfant l'un de l'autre), sans rien créer ni détruire pendant ce temps. Vos variables partagées restent à protéger
(`std::atomic`).

```cpp
parallelFor(balles.size(), fn);       // petits paquets pris au fur et à mesure (3e paramètre : taille d'un paquet)
parallelForEven(balles.size(), fn);   // parts égales (3e paramètre : nombre de parts)
game.setThreadCount(4);               // dans main : fils gardés prêts (défaut : un par cœur, moins un)
```

Un fil qui tourne seul (`every`, `startThread`, `Service`) ne touche pas aux objets : l'appel est refusé, et le jeu s'arrête
avec son nom en debug et dev. Les fils d'une scène (`every`, `startThread`) demandent au fil principal ; un `Service`, lui,
publie ses résultats (`publish`), que la scène lit.

```cpp
every(1.0f, [this] {
    const Position cible = chercherChemin();
    onMainThread([this, cible] { position(ennemi) = cible; }); // à l'image suivante
});
```

## Service : à côté du jeu

```cpp
struct SauvegardeAuto : Service
{
    void start() override { setInterval(1.0f); }
    void update() override { /* read<Score>(), sceneName() */ }
    void stop() override { /* dernière écriture */ }
};

game.addService<SauvegardeAuto>(); // plusieurs possibles ; démarrés par run
```

Un service vit sur son propre fil. Il ne voit pas les scènes : seulement leur nom et ce qu'elles publient
(`publish(Score{12})`, une valeur par type). Un singleton à vous reste possible, avec vos verrous.

## Monitor : le surveillant

```cpp
struct Compteur : Monitor
{
    FpsState etat;
    void start() override { showView(cui::FpsView{.state = &etat}); } // par-dessus tout
    void update(float) override { etat.images = std::format("{:.0f}", frameStats().average); }
};

game.addMonitor<Compteur>();
```

Un `Monitor` est une scène qu'on ne quitte jamais : il passe après la scène à chaque image, voit `currentScene()` (ou
`currentScene<Niveau>()`), et peut tout ce qu'une scène peut. Il ne tourne pas sur un fil : un traitement long retient
l'image. Son interface est dessinée au-dessus mais ne reçoit pas encore les clics.

## Voir ce qui se passe : outils de debug et liste des objets

**F12** ouvre les outils de debug du moteur dans tout jeu `Game` (ceux de la démo, [Outils de debug](/guides/interface/outils-debug/)) :

| Onglet | Ce qu'on y voit |
| --- | --- |
| Console | le journal du moteur ; commandes `help`, `objects` (les objets de la scène), `scene` (son nom) et `scene menu` (en changer), `quit` |
| Widgets | l'arbre de l'interface affichée (`showView`) |
| Entities | les entités du monde avec leurs composants (position, maillage, lumière...), modifiables ; un objet nommé montre son nom : « balle (sphere) », « boss (model, inactive) » pour un objet inactif |
| Profiler | la scène et son nombre d'objets, les monitors, la durée des images, le rythme de la physique, puis les mesures nommées du moteur |

Ils sont là en debug et en dev, pas dans la version finale : là, la touche n'ouvre rien et l'écrit une fois dans le journal
(`make exemple-run` construit l'exemple en debug). Ce qu'ils prennent ne va pas au jeu : la souris au-dessus du
panneau, le clavier pendant qu'on écrit dans la console, et la touche qui les ouvre.

```cpp
game.setDebugTools(true);          // aussi dans la version finale (false : jamais)
game.setDebugToolsKey(Key::F9);    // une autre touche
game.debugTools()->console().add("vie", "vie : remet la vie à 100", ...); // une commande à vous
```

Depuis le code, la scène dit ce qu'elle contient : seulement ce qu'elle a créé (formes, modèles, objets de fichiers,
lumières), dans l'ordre de création, sans les entités internes du moteur.

```cpp
cube({.position = {0, 1, 0}}).setName("caisse");    // un nom à vous
Entity caisse = find("caisse");                     // le premier objet de ce nom (vide : aucun)

for (const ObjectInfo &o : objects())               // une copie de l'état actuel
    std::println("{} {} à {} {}", o.name, kindName(o.kind), o.position.x, o.group);
std::size_t n = objectCount();
```

`ObjectInfo` donne la poignée (`entity`), le genre (`kind` : `Cube`, `Sphere`, `Plane`, `Model`, `File`, `SunLight`,
`PointLight`, `AmbientLight`), le nom, la position, la visibilité (une lumière : toujours vraie), le nom du groupe, le fichier
(`model("hero.glb")` : le chemin ; `object("props/rocher")` : le nom) et `active` (faux après `setActive(false)`). `objects`, `objectCount` et `find` sont publics : un
`Monitor` les lit sur la scène en cours.

```cpp
struct Compteur : Monitor
{
    void update(float) override
    {
        if (const Scene *scene = currentScene())
            etat.scene = std::format("{} : {} objets", sceneName(), scene->objectCount());
    }
};
```

## Performances : une forme ne coûte pas un appel de dessin

Les cubes, sphères et plans d'un même genre sont dessinés ensemble, en **un** appel de dessin, quelle que soit leur taille ou
leur couleur, et leurs ombres en un appel par genre et par vue d'ombre. Ajouter une forme en jouant ne compile rien et ne gèle
pas le jeu : au début de chaque scène, le moteur prépare d'avance ce qui les dessine (« préchauffage »).

```cpp
for (int i = 0; i < 100; ++i)
    sphere({.position = {i * 1.5, 0.5, 0.0}, .color = Color::random()});   // 100 balles : 1 appel, 1 appel d'ombre par vue

sol.setShadow(Shadow::Static);          // les formes fixes forment un lot figé : leur ombre reste en cache
temoin.setInstanced(false);             // cette forme est dessinée seule (un appel à elle)
game.setWarmUp(false);                  // pas de préchauffage (préparé à la première forme de chaque genre)
```

`frameStats()` compte les appels de l'image précédente, et le profileur des outils de debug (F12) les affiche :

```cpp
const FrameStats f = frameStats();
std::println("{} appels ({} formes instanciées), ombres : {} appels", f.drawCalls, f.instances, f.shadowDrawCalls);
```

Dessinés seuls, un appel chacun : les modèles (un par maillage du modèle), les formes texturées, celles passées à
`setInstanced(false)`. Le détail est dans la [référence](/reference/api-simple/#performances--appels-de-dessin).

## Limites

- Animation : la couche du corps entier ne mélange que deux poses, un fondu lancé pendant un fondu peut donc sauter un peu ; ni
  le poids ni les os d'une couche ne changent après la lecture (G850 à G856) ; `playWhile` ne joue que sur tout le corps et sa
  condition n'a pas de seuil double (G870 à G879) ; un modèle caché, inactif ou dont le niveau de détail n'a pas le clip ne fait pas avancer son clip ; pas d'appel à chaque
  tour d'un clip en boucle (G830 à G839).
- Attentes : `stop()` d'un `every` n'attend pas l'appel en cours ; un `Timer` n'est pas gardé par `OROSMO_KEEP` (fini après un
  rechargement) ; `repeat` est précis à un pas et tourne au plus une fois par pas ; un `Random` n'expose pas son état pour une
  sauvegarde (G802, G803, G840, G841).
- Noms de scène : la casse n'est repliée que pour les lettres latines, grecques et cyrilliques, et les formes Unicode
  décomposées ne sont pas comparées (G842) ; noms et chemins non vérifiés sous Windows et macOS (G844).
- Son : les fichiers sont lus en entier en mémoire au premier appel (environ 23 Mo par minute de stéréo), sans lecture en
  continu ; pas d'échos, pas d'effet Doppler.
- Matériaux PBR complets (relief, métal...) et sauvegarde d'une scène passent encore par `app()`.
- Scènes en direct : les `Service` ne sont pas rechargés ; pas de pointeurs, de `map` ni de poignées autres qu'`Entity` et
  `Group` dans `OROSMO_KEEP` ; chaque version de la bibliothèque reste chargée jusqu'à la fin ; un `Monitor` ajouté par `main` ne
  voit pas les scènes de la bibliothèque ; Windows et macOS non vérifiés (G720 à G729).
- Outils de debug (F12) : le profileur reçoit la durée de chaque image, sans séparer processeur et carte graphique ; la
  liste des entités en montre 200 au plus ; un objet sans nom n'y est reconnu que par son genre (G690, G691).
- Appels de dessin : les modèles et les formes texturées ne sont ni instanciés ni préchauffés ; les formes fixes ne sont pas
  fusionnées en un maillage ; avec des sorties auxiliaires (AOV), les formes sont dessinées seules ; le cache des shaders compile
  encore au premier lancement sur une machine (G692 à G698).
- Objets et groupes en fichiers : relus à chaque appel (pas de cache), pas de rechargement à chaud des JSON ; un groupe de fichier
  imbriqué devient un seul `Group` (G663 à G665).
- Préparer une scène : un modèle ou une texture est fait d'un coup sur le fil principal (une image peut dépasser le budget de
  la durée d'un modèle) ; les pipelines des modèles sont encore construits à la première image de la scène ; les modèles fabriqués
  par le programme (`model(Model)`, `mesh(Model)`) ne se préparent pas ; pas de préparation avant `run` ; pas d'écran
  d'attente tout fait : la scène actuelle continue (G699 à G703).
