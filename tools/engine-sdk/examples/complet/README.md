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
| sons : rebond de la balle (`playSoundAt`), musique du menu (`playMusic`) ; fichiers et licences dans `res/sons/` | `src/scenes/balle.hpp`, `src/scenes/menu.hpp`, `res/sons/LICENCES.md` |
| `Monitor` : compteur d'images par-dessus tout | `src/compteur.hpp`, `src/FpsView.cui` |
| `Service` : travail à part, messages | `src/sauvegarde_auto.hpp` |
| clavier, souris, manette, objets, caméra, lumières, affichage en jeu | `src/scenes/collecte.hpp` |

## Lancer

Créez un projet, puis remplacez son dossier `src/` par celui-ci (sans `src/game/`, le projet se construit en release) :

```bash
orosmo init exemple && cd exemple
rm -rf src && cp -r <ce dossier>/src .
cp -r <ce dossier>/res .                      # les sons ; un `res/` du projet remplace celui du moteur...
cp -rn "$(orosmo path "$(sed -n 's/^OROSMO_VERSION *:= *//p' config.mk)")"/res/. res/ && chmod -R u+w res   # ...on y remet la police et les thèmes
make run
```

## Sons

`res/sons/rebond.ogg` (un court choc, joué à la place de la balle à chaque rebond) et `res/sons/menu.ogg` (musique du menu,
en boucle). Les deux sont CC0 : auteurs, sources et dates dans `res/sons/LICENCES.md`. Sans le dossier `res/`, le jeu s'arrête
au premier son avec le nom du fichier manquant.

## Pas montré ici

Textures (`.texture` sur une forme) et modèles animés (`model`, `play`, avec des fichiers glTF) : voir le guide de l'API simple. Matériaux PBR complets
et sauvegarde d'une scène entière : par `app()`. Modifier une scène ou une vue demande de relancer (`make run`).
