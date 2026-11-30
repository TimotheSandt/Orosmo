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
| ombres : qualité, décor fixe en cache, résolution d'une lumière | `src/main.cpp`, `src/scenes/balle.hpp` |
| `Monitor` : compteur d'images par-dessus tout | `src/compteur.hpp`, `src/FpsView.cui` |
| `Service` : travail à part, messages | `src/sauvegarde_auto.hpp` |
| clavier, souris, manette, objets, caméra, lumières, affichage en jeu | `src/scenes/collecte.hpp` |

## Lancer

Créez un projet, puis remplacez son dossier `src/` par celui-ci (sans `src/game/`, le projet se construit en release) :

```bash
orosmo init exemple && cd exemple
rm -rf src && cp -r <ce dossier>/src .
make run
```

## Pas dans l'API simple pour l'instant

Modèles animés, textures, matériaux, sauvegarde d'une scène entière : par `app()`, l'application complète. Modifier une
scène ou une vue demande de relancer (`make run`).
