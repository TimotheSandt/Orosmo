# Jalon « API simple » : jeux écrits avec `oro::Game` et `oro::Scene`

Demandé par l'auteur le 2026-11-28 (A100), hors des jalons numérotés de `docs/05-PLAN_PAR_JALONS.md`. Branche
`milestone/API`, à proposer à `dev`. Version inchangée dans les fichiers (`0.7.0`) : **aucun numéro n'a été attribué à ce
jalon**, à décider par l'auteur (voir « À confirmer »). Ni tag ni release.

Lots 1 à 4 : PR #54 à #57, fusionnées dans `milestone/API`. Lots 5 à 15 et corrections de revue : PR #67
(`feat/API-15-son`), qui contient les branches des PR #58 à #66 et #68.

## Ce qui change

Une couche au-dessus de la façade `app::Application` : espace de noms `oro`, un seul en-tête `<orosmo/orosmo.hpp>`, un jeu
fait de scènes (une classe, une chargée à la fois). Guide : `site/src/content/docs/guides/application/api-simple.md`.

| Lot | Sujet | Contenu | Cas de test |
| --- | --- | --- | --- |
| 1 | Scènes | `oro::Game`, `oro::Scene`, `fixedUpdate` à rythme réglable, entrées, `data<T>()` ; `Simulation::setStep`, `MeshBuilder::addSphere` | `API-01` (`tests/app/simple_tests.cpp`, `tests/sim/simulation_tests.cpp`) |
| 2 | Services, monitors, fils | `Service`, `Monitor`, `publish` / `read`, fils d'une scène, `Color::random`, `frameStats` | `API-02` |
| 3 | Actions | boutons et axes par scène ou communs, `started` / `active` / `ended` / `value`, `bind` | `API-03` |
| 4 | Ombres | `Game::enableShadows`, formes simples qui reçoivent les ombres | `API-04` |
| 5 | Fils et déplacements | `positionOf`, `setPosition`, `parallelFor`, `onMainThread`, refus des appels depuis un fil qui tourne seul | `API-05` (`tests/scene/world_tests.cpp` aussi) |
| 6 | Réglages des ombres | qualité, `setCastShadows`, `setStatic`, cache, résolution et priorité d'une lumière | `API-06` |
| 7 | Exemple complet | `tools/engine-sdk/examples/complet` (menu, deux scènes), livré dans le paquet | `make e2e-init` |
| 8 | Lissage | affichage entre deux pas de physique, `setSmoothing`, `teleport` | `API-08` |
| 9 | Programme de départ | `orosmo init --simple` (`tools/engine-sdk/template-simple`) | `make e2e-init` |
| 10 | Textures et modèles | `Shape::texture`, `model`, `play`, `animations` | `API-10` |
| 11 | Transformations | `scale`, `rotationOf`, `rotate`, `setVisible` | `API-11` |
| 12 | Distance des ombres | `setShadowMaxDistance` par objet, par scène, pour le jeu | `API-12` |
| 13 | Niveaux de détail | `setLod`, `setShadowLod` | `API-13` |
| 14 | Ombres dédiées | `setShadow`, `setShadowImportance`, deux résolutions ; plugin d'ombres et shader récepteur (Vulkan et OpenGL) | `API-14` (`tests/app/simple_tests.cpp`, `tests/renderer/shadow_tests.cpp`) |
| 15 | Son | module `audio` (WAV, MP3, FLAC, OGG, mixeur, carte son, obstacles) et façade (`playSound`, `playSoundAt`, `playSoundOn`, `playMusic`) | `API-15` (`tests/audio/audio_tests.cpp`, `tests/app/simple_sound_tests.cpp`) |

Les noms `API-nn` sont des numéros de lot de ce jalon, pas des identifiants de `docs/02` : aucun état de `docs/02` n'est
modifié ici.

Dernier correctif (G647) : après `Game::detach()` depuis un pas physique, la même application refusait un nouvel `attach`
(`addSystem: a system named oro.fixedUpdate already exists`). Reproduit par un test avant correction ; le système resté
inscrit est maintenant retiré à l'image suivante, ou par le prochain `attach` du même jeu. Limite : un **autre** jeu doit
attendre qu'une image ait passé.

### Ce qui change hors de la façade

- Module neuf `audio` (`libaudio.a`, niveau 1 de `tools/layers.json`, ne dépend que de `core`).
- Dépendance neuve : **miniaudio 0.11.26** (`vcpkg.json` ; Unlicense ou MIT-0). Sur un dépôt déjà installé, relancer
  `~/vcpkg/vcpkg install`. OGG est lu par `stb_vorbis` (paquet `stb`, déjà présent).
- `mk/engine.mk`, paquet du SDK et CMake mis à jour pour `libaudio.a`.
- `docs/01` : le son de base entre dans le périmètre (décision de l'auteur du 2026-11-30).

## Commande de démo

La démo unique `apps/demo` n'utilise pas l'API simple (elle est inchangée). La démonstration du jalon est le programme de
départ et l'exemple complet :

```bash
make all-debug && make e2e-init     # paquet, outil orosmo, exemple complet et « orosmo init --simple » construits et capturés
```

À la main, avec un moteur installé depuis le paquet (`tools/engine-sdk/examples/complet/README.md`) :

```bash
orosmo init depart --simple && cd depart && make run
# exemple complet : orosmo init exemple && cd exemple && rm -rf src && cp -r <paquet>/examples/complet/src . && make run
```

Pour le son : l'exemple de la section « Son » du guide (aucun des deux programmes ci-dessus ne joue de son).

## Preuves

CLONE_RESULTS

## À confirmer par l'auteur

Choix pris sans réponse de l'auteur ; le détail est dans `docs/QUESTIONS.md`.

- **A100** : `showMenu` (la manette y navigue) distinct de `showView` ; `gamepadNavigation` désactivée par défaut. Espace de
  noms `oro` (validé), écart avec `docs/03` §7.
- **A101** : l'API simple reste une option (`orosmo init --simple`) ; en faire le départ par défaut retirerait la logique
  rechargée à chaud des nouveaux projets.
- **A102** (ombres) : la réserve d'images garde la taille de la qualité (`{.fixed = 4096, .moving = 1024}` donne 2048 / 1024
  en `High`) ; résolution d'une ombre dédiée fixée par la qualité ; sens de `ShadowImportance` (`Hero`, `Normal`, `Minor`
  à 15 m) ; ombres dédiées pour le soleil seulement.
- **A103** (son) : module `audio` à côté de `platform` (le schéma de `docs/03` §1 n'est pas modifié) ; mixage écrit dans le
  module ; nom `playSoundOn` ; un changement de scène arrête aussi les sons d'un `Monitor` ; `setManualSoundRendering`.
- **A104** (proposition) : le point « qualité d'ombre selon l'importance » de M10 est couvert pour l'essentiel par les lots 12
  à 14 ; `docs/05` n'est pas modifié.
- **Module `app`** (A79, choix 3, déjà en attente depuis M8) : toute l'API simple y est.
- **Numéro de version** de ce jalon, et `docs/releases` sous le nom `API`.

## Non fait, et pourquoi

| Sujet | État | Manque |
| --- | --- | --- |
| Rechargement à chaud des scènes | non fait, reporté | G603 |
| Matériaux PBR complets, sauvegarde d'une scène | passent encore par `app()` | G602 |
| Interface d'un `Monitor` sans entrées ni rechargement | non fait | G606 |
| Temps GPU dans `frameStats` | non fait | G607 |
| Garde contre les fils qui tournent seuls | partielle | G608, G610 |
| Niveaux de détail | une copie par objet, `setLod` pour les modèles seulement, bascule nette | G612 à G614 |
| Ombres dédiées et deux résolutions | soleil seulement, cadre fixe, coût GPU non mesuré, bornées par l'atlas | G620 à G623, G626 |
| Son | pas de lecture en continu, pas d'échos, ni Doppler, ni devant / derrière | G640 à G645 |
| Remarques de revue non traitées | notées | G625 |
| Tests liés à l'horloge réelle | peuvent échouer sur une machine très chargée | G646 |
| Partie non rejouable si le rythme de physique change | limite | G600 |
| Gain de la boucle parallèle | non mesuré | G609 |
| Pages du site | guide de l'API simple, `reference/en-tetes` et `interne/couches` citent le module `audio` ; pas de page `interne/` qui lui soit propre ; relecture du site contre le code et build local du site non faits ici (la CI construit le site) | à faire |

## Non prouvé

- **Aucun son n'a été écouté.** Les tests vérifient les échantillons calculés ; sur la carte son réelle, seules l'ouverture
  et la lecture d'un silence ont été essayées (lot 15), et `audio::Device` n'a pas de test automatique (G641).
- **Aucun essai visuel dans une fenêtre** : toutes les preuves de rendu sont hors écran (pixels et captures). Clavier, souris
  et manette réels non essayés : entrées simulées (G604).
- Windows (MinGW) et macOS : par la CI seulement (compilation et tests de cette CI) ; ombres dédiées et son non vérifiés par
  pixels ni sur carte son hors Linux (G624, G641).
- Un seul GPU (Intel Arc, Mesa).
