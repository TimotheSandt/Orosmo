# orosmo-assets

Outil en ligne de commande (API-21) : compile le dossier d'assets d'un projet (`*.object.json`, `*.group.json`) en fichiers `.asset`.

```bash
orosmo-assets <assets> <sortie> [--quiet] [--preload-only]   # code 0 : tout compilé ; 1 : au moins une erreur ; 2 : usage
orosmo build-assets                           # depuis un projet : make assets (toujours en release)
```

- **Rôle** : enveloppe de `assets::buildAssets` (`include/orosmo/assets/asset_build.hpp`) ; toute la logique est dans la bibliothèque et testée par `tests/assets/asset_build_tests.cpp`.
- **Construction** : livré en source dans le paquet (`tools/assets/orosmo_assets.cpp`), construit par le Makefile du projet avec le moteur installé (`make assets`, `make release`) : aucun binaire de plus à distribuer. Il n'existe qu'en release ; le développement lit les JSON.
- **Sortie** : en miroir de la source (`assets/props/a.object.json` -> `bin/release/assets/props/a.asset`). Un fichier dont les octets ne changent pas n'est pas réécrit.
- **Préchargement (API-36)** : `assets/preload/<scène>.preload.json` -> `bin/release/assets/preload/<scène>.preload.asset` (format dans `include/orosmo/assets/preload_asset.hpp` et `docs/FORMATS.md`) ; un `.preload.asset` sans source est retiré ; `--preload-only` ne compile que ce dossier (`make release`, après `--test-new-scenes`). L'ancien `assets/preload.learned.json` n'est plus copié (avertissement).
- **Shaders (API-42)** : les sources GLSL (`*.comp`, `*.glsl`, `*.vert`, `*.frag`) sont copiées telles quelles au même chemin (`assets/shaders/erosion.comp` -> `bin/release/assets/shaders/erosion.comp`) : le jeu final les compile à leur premier chargement (`Scene::compute`, `addEffect`) puis les lit du cache SPIR-V de l'utilisateur. Pas avec `--preload-only`. Une copie dont la source a disparu n'est pas retirée.
- **Dépendances** : `libassets.a` et `libcore.a` (ensemble des archives du moteur au lien) ; aucune API graphique.
- Guide : `site/src/content/docs/guides/contenus/objets-et-groupes.md`.
