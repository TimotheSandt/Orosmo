---
title: Explorer la démo
description: Lancer la démo du dépôt et activer chaque fonction du moteur par une option de ligne de commande.
sidebar:
  order: 5
---

La démo (`apps/demo/`) est la seule application du dépôt. Elle montre le moteur et la bibliothèque d'interface ; son code
(`apps/demo/src/demo_game/game.cpp`) est aussi la meilleure source d'exemples. Pour la lancer sans rien compiler, la
[télécharger](#télécharger-la-démo) ; pour la modifier, [compiler le moteur](/demarrer/compiler-le-moteur/) d'abord.

## Télécharger la démo

Chaque release (à partir de celle qui suit M10 bis) porte la démo toute prête, à côté du moteur, pour Linux x64 et
Windows x64 (macOS : pas encore, G1235) :

| Système | Fichier | Lancer |
|---|---|---|
| Linux x64 (glibc 2.38 ou plus récente : Ubuntu 24.04 et suivants) | [`orosmo-demo-linux-x64.tar.gz`](https://github.com/TimotheSandt/Orosmo/releases/latest/download/orosmo-demo-linux-x64.tar.gz) | `tar -xzf orosmo-demo-linux-x64.tar.gz && ./orosmo-demo-linux-x64/Orosmo` |
| Windows x64 | [`orosmo-demo-windows-x64.zip`](https://github.com/TimotheSandt/Orosmo/releases/latest/download/orosmo-demo-windows-x64.zip) | extraire, puis `Orosmo.exe` |

Rien à installer en dehors du pilote graphique : Vulkan 1.3 (par défaut), sinon OpenGL 4.3, choisi tout seul (la raison du
repli est affichée). L'archive contient le programme, `res/` (shaders, police, thèmes), `assets/` (la boule de verre de la
scène `lighting`), un `README.md` (options, touches, pilotes) et les licences. Les binaires ne sont pas signés : Windows
peut afficher l'avertissement SmartScreen (« Informations complémentaires », puis « Exécuter quand même »). Le programme
trouve ses fichiers à côté de lui : il se lance depuis n'importe quel dossier. Les options sont celles de la suite de cette
page (`Orosmo --scene lighting`, `Orosmo --api opengl`…).

La même archive se construit depuis le dépôt : `make demo-package` (après les dépendances de
[Compiler le moteur](/demarrer/compiler-le-moteur/)) écrit `dist/orosmo-demo-<plateforme>.tar.gz` (Windows : `.zip`), la
commande de la CI de release.

## Lancer

```bash
make run                                   # sans option
make run ARGS="--scene lighting"           # avec options (aussi run-debug et run-release)
apps/demo/bin/debug/main --shadows on      # ou lancer le binaire
```

Par défaut la démo affiche la scène et le panneau de performances. Les touches :

| Touche | Effet |
|---|---|
| `Échap` ou `F1` | ouvre l'interface complète ; la ferme si elle est ouverte. N'arrête jamais la démo (bouton `Quit`) |
| `Ctrl+F` | niveau suivant du panneau de performances : off, fps, full, graph |
| `Z` `Q` `S` `D`, `Espace`, `Maj gauche` | avance, gauche, recule, droite, monte, descend. La démo suppose un clavier AZERTY : sur QWERTY, ce sont les touches W, A, S, D qui sont aux mêmes places que Z, Q, S, D de l'AZERTY, mais `kZ` désigne la touche qui porte la lettre Z (celle du bas à gauche). Pour lier W A S D, voir [Fenêtre, clavier et souris](/guides/application/fenetre-entrees/) |
| clic droit maintenu | oriente la caméra (le curseur est capturé) |
| `A` / `E` | caméra plus rapide / plus lente tant qu'elles sont tenues |
| `F11` | plein écran sans bordure |
| `F12` | outils de debug : console, inspecteurs des widgets et des entités, profileur |
| `Tab`, flèches, `Entrée` ; manette | navigation au clavier ou à la manette dans l'interface |

L'interface complète a des onglets (`scene`, `widgets`, `controls`, `color`, `windows`, `layout`, `themes`), un choix de
thème, de cadence d'images et de minuteries GPU, un journal d'événements et un bouton « Capture PNG ». Un onglet ou un
thème s'ouvre directement avec `--tab` et `--theme`.

## Une option par fonction

| Pour voir | Commande (après `apps/demo/bin/debug/main`) | Guide |
|---|---|---|
| Ombres en cascade | `--shadows on` | [Ombres](/guides/rendu-3d/ombres/) |
| HDR, bloom, étalonnage | `--post full` | [Post-traitement](/guides/rendu-3d/post-traitement/) |
| Anticrénelage | `--aa smaa` (ou `fxaa`, `taa`) | [Anticrénelage](/guides/rendu-3d/anticrenelage/) |
| 64 lumières, forward+ | `--lighting forwardplus --lights 64` | [Lumières](/guides/rendu-3d/lumieres/) |
| 10 000 objets instanciés | `--instances 10000` | [Instancing et culling](/guides/rendu-3d/instancing-culling/) |
| Culling sur le GPU | `--instances 10000 --gpu-driven on` | [Culling sur le GPU](/guides/rendu-3d/rendu-gpu/) |
| Transparents et 2D dans le monde | `--scene mixed` | [Transparence](/guides/rendu-3d/transparence/) |
| Personnage animé et foule de 1000 agents | `--scene anim` | [Squelettes](/guides/animation/squelettes/) |
| Éclairage avancé : lumières de surface, sondes, reflets, boule de verre | `--scene lighting` (touches 1 à 7 : un effet chacune) | [Éclairage avancé](/guides/rendu-3d/eclairage-avance/) |
| Paysage low poly, longues ombres | `--scene valley --shadows on --post full` | [Ombres](/guides/rendu-3d/ombres/) |
| Le même paysage au crépuscule, bloom | `--scene valley-dusk --shadows on --post full` | [Post-traitement](/guides/rendu-3d/post-traitement/) |
| Normales, surdessin, filaire… | `--debug-view normals` | [Debug visuel](/guides/rendu-3d/debug-visuel/) |
| Qualité des ombres | `--shadows on --shadow-quality low` | [Ombres](/guides/rendu-3d/ombres/) |
| Outils de debug ouverts | `--debug-tools --debug-tab entities` | [Outils de debug](/guides/interface/outils-debug/) |
| Simulation de 500 agents sans fenêtre, rejouable | `--sim-agents 500 --seed 42` | [Simulation à pas fixe](/guides/scene/simulation/) |

`--aa taa` se combine avec `--instances` depuis M10 bis L10 (les instances écrivent leurs vecteurs de mouvement). Toutes les valeurs sont
dans [Options de la démo](/reference/options-demo/).

La démo garde l'API bas niveau. Le rechargement à chaud de la logique de jeu et des vues `.cui` se montre avec le projet
créé par `orosmo init` : voir [Logique de jeu rechargeable](/guides/scene/logique-rechargeable/) et
[Vues rechargées à chaud](/guides/interface/rechargement-vues/).

## Captures hors écran

```bash
apps/demo/bin/debug/main --api opengl --headless --capture /tmp/captures    # scene.png et ui.png
apps/demo/bin/debug/main --headless --ui off --shadows on --capture /tmp/ombres --capture-frames 5
```

`--headless` n'ouvre aucune fenêtre ; la démo rend `--capture-frames` images (10 par défaut), écrit `scene.png` (la scène)
et `ui.png` (scène et interface), puis quitte. `make demo-capture` rend toute la série de captures de référence. Voir
[Cadence d'images, mode sans fenêtre, captures](/guides/application/cadence-captures/).

## Limites

`--direct-present` (Vulkan) peut faire scintiller l'image à très haute cadence sans vsync ; `--direct-present off` revient
à la copie. Voir [`docs/GAPS.md`](https://github.com/TimotheSandt/Orosmo/blob/dev/docs/GAPS.md).
