# API simple, lots 1 à 42, et nouveau plan (`dev` → `main`)

## Résumé

Le jalon « API simple » (A100) : une couche au-dessus de la façade (`<orosmo/orosmo.hpp>`, espace de noms `oro`) pour écrire
un jeu fait de scènes. 42 lots, entrés dans `dev` par les PR #54 à #57, #67, #70, #72 et #69. Détail lot par lot :
`docs/releases/API.md`.

- **Scènes et boucle** : `oro::Game`, `oro::Scene`, physique à rythme fixe avec lissage, entrées et actions (`pressed`,
  `held`, `released`), services et monitors, boucles parallèles, hasard (`oro::random`, `oro::Random`), minuteries
  (`after`, `repeat`, `every` → `Timer`).
- **Objets** : formes, textures, modèles glTF, réglages chaînés (`Entity`), groupes, objets et groupes en fichiers
  (`*.object.json`, `*.group.json`, `.asset` compilés), `setActive`, outils de debug (F12).
- **Rendu** : ombres (qualité, distance, niveaux de détail, ombres dédiées, deux résolutions, `NoReceive`), une forme = un
  appel de dessin, lumières inactives, projecteur, lueur et bloom automatique, compute (`compute`, `gpuBuffer`,
  `gpuImage`, `heightPlane`, `addEffect`).
- **Animation** : `play` avec fondu, `onEnd`, couches (`playOn`, `playOver`), animation par défaut, `playWhile` avec
  priorité.
- **Chargement** : préparer une scène sans figer le jeu, `desyncStart`, préchargement appris (un fichier par scène,
  compilé pour la version finale), arrière-plan depuis `update` (`inBackground`, `background`).
- **Son** : module `audio` (WAV, MP3, FLAC, OGG, 3D, obstacles), sons déclarés.
- **Outils** : exemple complet, `orosmo init --simple`, `make exemple`, scènes modifiées en direct (rechargement à chaud).
- **Plan** (PR #71) : M10 devient « Éclairage avancé », M10 bis « Finition » (dont l'accès au ray tracing dans le RHI),
  M16 « Éditeur » ; voxels et ray tracing complet : addons de l'auteur.

## Changements à connaître

- Module neuf `audio` (`libaudio.a`) et dépendance neuve **miniaudio** : relancer `~/vcpkg/vcpkg install` à la racine.
- Nouveau cache utilisateur `<données utilisateur>/Orosmo/shader_cache` (`OROSMO_SHADER_CACHE_DIR`).
- **Ruptures de l'API simple** au fil des lots : actions renommées (lot 30), `play` des sons → `playSound*` (lot 28),
  `play(e, clip)` joue une fois (lot 39), couches d'animation renumérotées (lot 41).
- Projets `orosmo init --simple` : la liste des scènes est dans `src/game/scenes.cpp` (`OROSMO_SCENES`).
- `docs/01` : le son de base entre dans le périmètre. Version inchangée (`0.7.0`) : numéro du jalon à décider.

## À confirmer par l'auteur

A100 à A113 et A115 à A128 de `docs/QUESTIONS.md` (chaque entrée sépare les décisions de l'auteur des choix de l'IA) ; le
numéro de version du jalon.

## Commande de démo

```bash
make all-debug && make e2e-init          # paquet, exemple complet et « orosmo init --simple » construits et capturés
make exemple-run ARGS="--api opengl"     # l'exemple complet, en projet
```

## Tests

Clone propre de `dev` à `8efe2806`, Linux x64, g++ 13.3, Intel Arc, Mesa 26.1.6 : `make all-debug` sans avertissement ;
`demo-test-unit` 711 / 711 ; suites GPU (OpenGL et Vulkan, fenêtre comprise) 560 / 560 ; `make check`, `make cui-test`,
`make e2e-init`, outils Python (47) verts ; site : 80 pages, liens et ancres sans erreur. CI des PR #70, #72 et #69 verte
(ASan + UBSan, TSan, Linux x64 et arm64, MinGW, macOS) ; un test de durée relancé une fois sur arm64 (G646).

## Non prouvé

**Aucun son écouté** ; **aucun essai visuel dans une fenêtre** ; clavier, souris et manette réels non essayés (G604) ;
Windows et macOS par la CI seulement ; un seul GPU (Intel, Mesa) ; clang-format non lancé. Limites : G600 à G889 de
`docs/GAPS.md`.

🤖 Generated with [Claude Code](https://claude.com/claude-code)
