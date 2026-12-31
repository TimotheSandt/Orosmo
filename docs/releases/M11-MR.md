# M11 : modules et addons (`dev` → `main`, `v0.11.0`)

## Résumé

Jalon M11 de `docs/05`, développé sur `milestone/M11` un lot par PR (#215 à #227). Un jeu reçoit une fonction en plus, comme un effet de rendu, par une
commande : `orosmo addon add`. L'addon se compile avec le jeu, se branche tout seul au démarrage, et va aussi vite que le code du moteur. Sans addon, rien ne
change. Notes complètes : `docs/releases/M11.md`.

## Contenu

- **Format** : `module.json`, le même pour un module du moteur et un addon distribué à part ; `orosmo addon check` (L1).
- **Installer** : dossier, archive, adresse `https` ou nom d'un module du moteur ; `list`, `update`, `remove`, `pack` ; `orosmo.lock` avec empreintes (L2, L5, L6).
- **Compiler et brancher** : sources ou archives, shaders, ressources, paquets vcpkg ; fonction d'entrée appelée au démarrage (`orosmo/app/module.hpp`) ; le jeu
  peut la retenir (`manualModules`) (L3, L4).
- **Preuves** : module pilote `film-grain`, de bout en bout en CI (L7) ; même effet dans le moteur et en addon, même image, mêmes instructions, même temps (L8).
- **Écrire le sien** : guide du site et exemple `examples/render-addon`, un million de colonnes calculées, triées et dessinées par la carte graphique (L10).
- **Modèles de départ** : `orosmo init --template minimal`, `starter`, `simple`, `demo`, ou un de vos projets (L9).
- **Pendant la validation** (demandes de l'auteur) : l'API simple dans un addon, `module.addMonitor<M>()` (L12) ; demander le ray tracing de la carte (L13).

## Identifiants

`docs/02` (159 lignes suivies) : **Fait 112, Partiel 19, Absent 28** (`v0.10.0` : 105, 19, 33 sur 157). MOD-01 à MOD-04 et MOD-09 à MOD-11 passent à Fait.

## Changements à connaître

- **Projet créé avant la 0.11** : son `Makefile` ne connaît pas les addons. Lancer `orosmo self-update`, puis `orosmo update`, et répondre `y` pour le remplacer (il est gardé par
  défaut) ; s'il a été modifié, voir `docs/releases/M11.md`.
- **`make release`** vide `res/addons/` de la sortie avant d'y copier les addons présents.
- **`make add-dep`** ajoute les fonctions vcpkg qui manquent à un paquet déjà listé.
- **Dépendance** : `semver` (Rust), dans l'outil `orosmo` seulement.

## Commande de démo

```bash
orosmo init monjeu --template minimal && cd monjeu
orosmo addon add film-grain
orosmo addon add "$(orosmo path 0.11.0)/examples/render-addon"
# src/main.cpp : placeCamera({60.0f, 45.0f, 60.0f}, {0.0f, 10.0f, 0.0f});   au-dessus du relief
make debug && make run
```

## Tests

Linux x64, Pop!_OS 24.04 (base Ubuntu 24.04), g++ 13.3, Intel Arc intégré (Mesa 26.1.6), OpenGL 4.6 et Vulkan, depuis un **clone propre** de
`docs/M11-release`, vcpkg épinglé. Les tests graphiques, la parité et la vitesse sont ceux de `86611449`, après lequel seule la documentation change ; les autres
lignes viennent du même code, à une annotation près dans un fichier de test.


| Contrôle | Résultat |
| --- | --- |
| `make all-debug`, `make all-release` | OK, **0 avertissement** (`-Wpedantic -Werror`) |
| Suites sans GPU (`make demo-test-unit`) | **843 / 843 cas**, 808 377 assertions |
| Suites graphiques (`make demo-test-gpu`) | **951 / 951 cas**, 2 163 559 assertions ; les cas « GPU lightmapper » et « GPU cost » laissés à la CI |
| Parité OpenGL et Vulkan (`tools/demo_parity.py`) | OK : dans la tolérance, validation Vulkan à 0 message |
| `make check` | OK (couches, isolation des API, 195 en-têtes autonomes, calcul déterministe, jeu statique) |
| `make cui-test` | OK (18 cas d'erreur, 0 échec) |
| Outils Rust (`cargo test`) | 81 tests d'`orosmo`, 18 de `cui`, OK |
| `python3 -m unittest discover -s tests/tools` | 78 tests OK |
| `make e2e-init E2E_RELOAD_MAX=60` | OK : addons installés, compilés, retirés ; `film-grain` et `render-addon` changent l'image, la même d'un lancement à l'autre |
| `make addon-cost` | OK : image identique, 15 fonctions sur 15 aux mêmes instructions, tous les écarts de temps dans le bruit |

Avec la limite normale de 5 s, `make e2e-init` échoue sur cette machine : un projet `--simple` y est rechargé en 6,8 s (G1497, déjà vrai pour la 0.10.0).

## Non prouvé

Un seul GPU (Intel Arc, Mesa) et Mesa 25.2.8 en CI ; Windows et macOS par la CI seulement ; téléchargement d'un addon essayé à la main sur une vraie adresse, pas
en CI (G1509). Liste complète : `docs/GAPS.md`, G1500 à G1512.

## À décider

- Rien ne bloque. G1497 (rechargement d'un projet `--simple` en plus de 5 s sur cette machine) reste ouvert depuis la 0.10.0.

🤖 Generated with [Claude Code](https://claude.com/claude-code)
