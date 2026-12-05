# Exemple complet de l'API simple

Un menu, deux scènes, un écran de réglages et un écran de chargement qui montrent tout ce que l'API simple (`<orosmo/orosmo.hpp>`) sait faire. Lisez `src/main.cpp`
d'abord : il donne l'ordre de lecture.

| Sujet | Fichier |
| --- | --- |
| scènes, réglages, lancement, thème de l'interface (`simpleSettings`, `theme` : `argile`) | `src/main.cpp` |
| données entre scènes, fichier de sauvegarde | `src/sauvegarde.hpp` |
| interface `.cui`, boutons | `src/MenuView.cui`, `src/menu_state.hpp`, `src/scenes/menu.hpp` |
| physique à rythme fixe en parallèle (`parallelFor`), fil propre à une scène (`every`) | `src/scenes/balle.hpp` |
| actions et axes (clavier, souris, manette) | `src/main.cpp`, `src/scenes/balle.hpp`, `src/scenes/collecte.hpp` |
| ombres : qualité, drapeaux combinés (`Shadow::Static \| Shadow::Dedicated`), décor fixe en cache, résolution d'une lumière | `src/main.cpp`, `src/scenes/balle.hpp` |
| réglages chaînés sur l'objet (`sphere({...}).setShadow(...)`) | `src/scenes/balle.hpp` |
| groupes d'objets : réglages communs, un objet qui choisit autrement (`group("decor")`) | `src/scenes/balle.hpp` |
| niveaux de détail : maillage (`setLod`) et ombre (`setShadowLod`), maillages fabriqués avec `MeshBuilder` | `src/scenes/balle.hpp` (`sphereModel`) |
| objets et groupes décrits par des fichiers (`object("props/rocher")`, `loadGroup("rochers")`) : maillage glTF, texture, niveaux de détail (fichier et `autoLod`) et ombres dans le JSON ; JSON en debug, `.asset` compilés en release | `assets/`, `src/scenes/menu.hpp`, `src/scenes/balle.hpp` |
| sons : rebond de la balle déclaré comme une action (`static void sounds`, `playSoundAt("rebond", ...)`, anti-répétition : trois au plus ensemble au même endroit (`maxPerCooldown`), voix limitées, sons ignorés comptés), musique du menu (`playMusic`) ; fichiers et licences dans `res/sons/` | `src/scenes/balle.hpp`, `src/scenes/menu.hpp`, `res/sons/LICENCES.md` |
| `Monitor` : compteur d'images et de pas de physique (`frameStats`, `physicsStats`) par-dessus tout, nom de la scène et nombre de ses objets (`currentScene()->objectCount()`) | `src/compteur.hpp`, `src/FpsView.cui` |
| objets nommés (`.setName("balle")`), retrouvés par `find` et montrés par les outils de debug | `src/scenes/balle.hpp` |
| préparer une scène sans figer le jeu : `static void preload` de la balle, `prepareScene("balle")` dès l'ouverture du menu, barre et texte de progression (`sceneProgress`) | `src/scenes/balle.hpp`, `src/scenes/menu.hpp`, `src/MenuView.cui`, `src/menu_state.hpp` |
| changer vers une scène pas prête : écran de chargement (`game.setLoadingScene("chargement")`, `loadingTarget()`, barre en `.cui`) quand on lance la balle avant la fin de sa préparation ; fin de la collecte « en porte » (`prepareScene("menu")`, animation, `onSceneReady`, `changeSceneWhenReady("menu")`) ; le compteur montre la scène attendue | `src/main.cpp`, `src/scenes/chargement.hpp`, `src/ChargementView.cui`, `src/chargement_state.hpp`, `src/scenes/collecte.hpp`, `src/scenes/menu.hpp`, `src/compteur.hpp` |
| modifier les scènes en direct : liste des scènes et du compteur dans la bibliothèque de jeu (`OROSMO_SCENES`), valeurs gardées (`OROSMO_KEEP`), fil relancé après un rechargement (`reloaded()`) | `src/game/scenes.cpp`, `src/main.cpp`, `src/scenes/*.hpp`, `src/*_state.hpp` |
| écran de réglages d'un jeu (bouton « Réglages » du menu) : onglets Son, Image, Commandes ; volumes branchés sur `setVolume(Mix::Master / Music / Effects)` (un son d'essai pour les effets), qualité des ombres et synchronisation verticale (au lancement suivant), compteur d'images montré ou caché, liste des commandes ; gardés dans `data<Reglages>()` et `reglages.txt` ; focus et anneau dès l'ouverture (manette) ; variantes de thème `display`, `settingName`, `settingRow`, `keycap`, `buttonPrimary` | `src/scenes/reglages.hpp`, `src/ReglagesView.cui`, `src/reglages_state.hpp`, `src/sauvegarde.hpp`, `src/main.cpp`, `src/compteur.hpp` |
| `Service` : travail à part, messages | `src/sauvegarde_auto.hpp` |
| clavier, souris, manette, objets, caméra, lumières, affichage en jeu | `src/scenes/collecte.hpp` |

## Lancer

Depuis le dépôt du moteur, une commande construit l'exemple comme un projet d'utilisateur, puis le lance :

```bash
make exemple-run ARGS="--api opengl"     # ou `make exemple` pour seulement construire ; EXEMPLE_TYPE=release pour la version finale
```

L'exemple est construit en **debug** par défaut : les outils de debug (F12 : console, objets, profileur) n'existent qu'en debug
et en dev. Dans la version finale (`EXEMPLE_TYPE=release`), F12 n'ouvre rien et le dit une fois dans le journal
(`Game::setDebugTools(true)` les garde).

Le projet est dans `build/exemple/projet` (créé une fois par `orosmo init`) et le moteur dans `build/exemple/home`. À chaque appel,
`src/`, `assets/` et `res/` de ce dossier y sont recopiés, et le moteur aussi s'il a changé, fichier par fichier : un fichier
inchangé garde sa date, donc modifier une scène ne recompile que le jeu, et modifier le moteur le reprend. Rien n'a changé : quelques
secondes.

Sans le dépôt, créez un projet, puis remplacez son dossier `src/` par celui-ci (sans `src/game/`, le projet se construit en release) :

```bash
orosmo init exemple && cd exemple
rm -rf src && cp -r <ce dossier>/src .
cp -r <ce dossier>/res .                      # les sons ; un `res/` du projet remplace celui du moteur...
cp -r <ce dossier>/assets .                   # les objets et le groupe décrits par des fichiers
cp -rn "$(orosmo path "$(sed -n 's/^OROSMO_VERSION *:= *//p' config.mk)")"/res/. res/ && chmod -R u+w res   # ...on y remet la police et les thèmes
make run
```

Options de l'exemple (pas du moteur) : `--scene <nom>` commence par cette scène au lieu du menu, par exemple l'écran de
réglages (`make exemple-run ARGS="--scene reglages"`).

## Réglages

Le bouton « Réglages » du menu ouvre `scenes/reglages.hpp` : un panneau à gauche, la scène 3D derrière. Les curseurs et cases
de `ReglagesView.cui` écrivent dans `ReglagesState` ; la scène applique à chaque image ce qui a changé et le garde dans
`data<Reglages>()` (`sauvegarde.hpp`), écrit dans `reglages.txt` au retour au menu (Retour, Échap, Start ou B).

- **Son** : volume général, musique, effets (0 à 100 %), appliqués tout de suite (`setVolume(Mix::Master, ...)`). La musique du
  menu joue pendant le réglage ; chaque changement des effets joue un rebond d'essai (au plus un par dixième de seconde).
- **Image** : qualité des ombres (`ShadowQuality`) et synchronisation verticale sont choisies par `main` avant d'ouvrir la fenêtre
  (`game.enableShadows`, `simpleSettings().vsync`) : l'écran le dit, elles valent au lancement suivant. Le compteur d'images
  (`compteur.hpp`) se montre ou se cache tout de suite.
- **Commandes** : les touches et boutons déclarés par les scènes, recopiés dans la vue pour les montrer (l'API simple ne dit pas
  les touches d'une action ; `bind` les changerait).
- « Par défaut » remet les valeurs de `Reglages`. À l'ouverture, le premier curseur a le focus et son anneau (par `app().ui()`).

Capture de l'écran (Fig. 4 de l'accueil du site) : depuis `build/exemple/projet`, après `make exemple`, avec un
`reglages.txt` qui contient `general 80`, `musique 65`, `effets 90`, `ombres 2`, `vsync 0`, `compteur 0` (une ligne chacun) :
`bin/debug/main --api vulkan --headless --size 1280x720 --scene reglages --capture <dossier> --capture-frames 10` (fichier
`ui.png`).

## Voir ce qui se passe

**F12 ouvre les outils de debug** du moteur (en debug ; pas dans la version finale) : console (`objects` liste les objets de
la scène, `scene menu` change de scène, `help`), arbre de l'interface, entités du monde avec leurs composants (les objets
nommés par `setName` montrent leur nom : « balle (sphere) »), et profileur (durée des images, scène, nombre d'objets). Ce que
les outils prennent (la souris au-dessus d'eux, le clavier dans la console) ne va pas au jeu. Le compteur en haut à droite
affiche aussi la scène et son nombre d'objets.

## Objets et groupes en fichiers

`assets/props/rocher.object.json` décrit un rocher : le maillage `rocher.glb`, une texture de secours (`pierre.png`, utilisée
parce que le glTF n'en a pas), un niveau de détail en fichier (`rocher_loin.glb`, au-delà de 25 m) et un fabriqué par
simplification (`autoLod`, au-delà de 12 m), et un maillage plus simple pour l'ombre. `assets/props/borne.object.json` est une
forme (un cube) avec une ombre dédiée. `assets/rochers.group.json` place trois rochers et une borne dans un groupe et donne leurs
réglages communs (`defaults` : ordinaire, pas d'ombre au-delà de 50 m) ; la borne garde son ombre dédiée, écrite dans son fichier.

- `make debug` / `make run` en debug : le jeu lit ces JSON tels quels ; on les modifie, on relance.
- `make release` : les fichiers sont compilés en `.asset` sous `bin/release/assets/` (même arborescence), et le programme
  de la version finale ne lit qu'eux. `orosmo build-assets` les recompile seuls.

Les maillages sont de petits glTF (10 Ko et 3 Ko) et la texture une image de 16 x 16, écrits par un script de génération
(rocher bosselé déterministe), sans licence tierce.

## Préparer la scène suivante

Le menu prépare la scène de la balle dès qu'il s'ouvre (`prepareScene("balle")`) : ce que `Balle::preload` déclare (le groupe
`rochers`, l'objet `props/rocher`) et son son déclaré sont lus et décodés sur un autre fil, puis faits peu à peu (quelques
millisecondes par image), pendant que le menu tourne. La barre et le texte sous le bouton « La balle » montrent où elle en est
(`sceneProgress("balle")` : la scène écrit les valeurs dans `MenuState`, la vue ne fait que les afficher). Un clic quand elle est
prête change de scène sans rien lire ; un clic avant : le menu continue jusqu'à ce qu'elle le soit. Les sphères fabriquées par le
programme (`sphereModel`) ne sont pas des fichiers : elles sont encore faites au démarrage de la scène.

## Modifier les scènes en direct

En debug (`make exemple-run EXEMPLE_TYPE=debug ARGS="--reload auto"`), les scènes et le compteur sont dans la bibliothèque de
jeu (`src/game/scenes.cpp`) : modifiez `src/scenes/balle.hpp` et enregistrez ; le programme recompile la bibliothèque (une seconde
après le dernier enregistrement) et la recharge sans se fermer. La balle garde sa place, sa vitesse, ses rebonds et l'interface
(`OROSMO_KEEP` de `Balle`, `HudState`) ; le fil qui compte les secondes est relancé dans `Balle::reloaded`. Sans `--reload auto` :
F5. Une erreur de compilation s'affiche en haut à droite, le jeu continue avec l'ancien code. Mesure (Linux, Intel Arc) : 8 s de
compilation machine au repos (19 à 21 s chargée), 0,1 ms de remplacement.

## Sons

`res/sons/rebond.ogg` (un court choc, joué à la place de la balle à chaque rebond) et `res/sons/menu.ogg` (musique du menu,
en boucle). Les deux sont CC0 : auteurs, sources et dates dans `res/sons/LICENCES.md`. Sans le dossier `res/`, le jeu s'arrête
avec le nom du fichier manquant : au premier son pour la musique (`playMusic`), dès l'entrée dans la scène pour le rebond (son
déclaré, lu au démarrage de la scène).

Le rebond est déclaré dans `static void sounds(Sounds &s)` de `scenes/balle.hpp` : ignoré s'il a été lancé il y a moins de
50 ms à moins d'un mètre (une balle qui rebondit sur place, beaucoup de balles au même endroit), quatre au plus en même temps
(le plus ancien est coupé). La ligne du haut de la scène compte les sons ignorés (`soundStats("rebond").ignored()`).

## Pas montré ici

Textures dans le code (`.texture` sur une forme) et modèles animés (`model`, `play`, avec des fichiers glTF) : voir le guide de l'API simple. Matériaux PBR complets
et sauvegarde d'une scène entière : par `app()`. Les `Service` (`sauvegarde_auto.hpp`) ne sont pas rechargés : les modifier demande de relancer.
