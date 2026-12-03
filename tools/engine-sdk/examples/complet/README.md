# Exemple complet de l'API simple

Un menu et deux scènes qui montrent tout ce que l'API simple (`<orosmo/orosmo.hpp>`) sait faire. Lisez `src/main.cpp`
d'abord : il donne l'ordre de lecture.

| Sujet | Fichier |
| --- | --- |
| scènes, réglages, lancement | `src/main.cpp` |
| données entre scènes, fichier de sauvegarde | `src/sauvegarde.hpp` |
| interface `.cui`, boutons | `src/MenuView.cui`, `src/menu_state.hpp`, `src/scenes/menu.hpp` |
| physique à rythme fixe en parallèle (`parallelFor`), fil propre à une scène (`every`) | `src/scenes/balle.hpp` |
| actions et axes (clavier, souris, manette) | `src/main.cpp`, `src/scenes/balle.hpp`, `src/scenes/collecte.hpp` |
| ombres : qualité, drapeaux combinés (`Shadow::Static \| Shadow::Dedicated`), décor fixe en cache, résolution d'une lumière | `src/main.cpp`, `src/scenes/balle.hpp` |
| réglages chaînés sur l'objet (`sphere({...}).setShadow(...)`) | `src/scenes/balle.hpp` |
| groupes d'objets : réglages communs, un objet qui choisit autrement (`group("decor")`) | `src/scenes/balle.hpp` |
| niveaux de détail : maillage (`setLod`) et ombre (`setShadowLod`), maillages fabriqués avec `MeshBuilder` | `src/scenes/balle.hpp` (`sphereModel`) |
| objets et groupes décrits par des fichiers (`object("props/rocher")`, `loadGroup("rochers")`) : maillage glTF, texture, niveaux de détail (fichier et `autoLod`) et ombres dans le JSON ; JSON en debug, `.asset` compilés en release | `assets/`, `src/scenes/menu.hpp`, `src/scenes/balle.hpp` |
| sons : rebond de la balle (`playSoundAt`), musique du menu (`playMusic`) ; fichiers et licences dans `res/sons/` | `src/scenes/balle.hpp`, `src/scenes/menu.hpp`, `res/sons/LICENCES.md` |
| `Monitor` : compteur d'images par-dessus tout, nom de la scène et nombre de ses objets (`currentScene()->objectCount()`) | `src/compteur.hpp`, `src/FpsView.cui` |
| objets nommés (`.setName("balle")`), retrouvés par `find` et montrés par les outils de debug | `src/scenes/balle.hpp` |
| `Service` : travail à part, messages | `src/sauvegarde_auto.hpp` |
| clavier, souris, manette, objets, caméra, lumières, affichage en jeu | `src/scenes/collecte.hpp` |

## Lancer

Créez un projet, puis remplacez son dossier `src/` par celui-ci (sans `src/game/`, le projet se construit en release) :

```bash
orosmo init exemple && cd exemple
rm -rf src && cp -r <ce dossier>/src .
cp -r <ce dossier>/res .                      # les sons ; un `res/` du projet remplace celui du moteur...
cp -r <ce dossier>/assets .                   # les objets et le groupe décrits par des fichiers
cp -rn "$(orosmo path "$(sed -n 's/^OROSMO_VERSION *:= *//p' config.mk)")"/res/. res/ && chmod -R u+w res   # ...on y remet la police et les thèmes
make run
```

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

## Sons

`res/sons/rebond.ogg` (un court choc, joué à la place de la balle à chaque rebond) et `res/sons/menu.ogg` (musique du menu,
en boucle). Les deux sont CC0 : auteurs, sources et dates dans `res/sons/LICENCES.md`. Sans le dossier `res/`, le jeu s'arrête
au premier son avec le nom du fichier manquant.

## Pas montré ici

Textures dans le code (`.texture` sur une forme) et modèles animés (`model`, `play`, avec des fichiers glTF) : voir le guide de l'API simple. Matériaux PBR complets
et sauvegarde d'une scène entière : par `app()`. Modifier une scène ou une vue demande de relancer (`make run`).
