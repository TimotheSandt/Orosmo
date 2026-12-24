<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="site/src/assets/rendus/orosmo-mascotte-sombre-1600x900.webp">
    <img src="site/src/assets/rendus/orosmo-mascotte-clair-1600x900.webp" width="720" alt="Oro, le caillou mascotte d'Orosmo, posé au sol à côté d'une branche à grande feuille.">
  </picture>
</p>
<p align="center"><sub>Capture : Oro rendu par Orosmo (Vulkan), sans retouche.</sub></p>

# Orosmo

**Un en-tête, des scènes, un jeu.** Orosmo est un moteur de jeu 2D et 3D open source (Apache-2.0) écrit en **C++23**. Le
rendu passe par une couche d'abstraction graphique (le RHI) avec deux backends, **Vulkan** et **OpenGL 4.3** ; Metal est
prévu et n'existe pas encore. L'interface s'écrit dans un langage maison, le `.cui`, compilé en C++, et son apparence vient
de thèmes JSON.

**[Site](https://orosmo.gasshog.fr/)** · **[Documentation](https://orosmo.gasshog.fr/docs/)** ·
**[Installer](https://orosmo.gasshog.fr/installation/)** · [Fonctionnalités](https://orosmo.gasshog.fr/fonctionnalites/) ·
[État du moteur](docs/STATUS.md) · [Releases](https://github.com/TimotheSandt/Orosmo/releases)

> En développement (version 0.x) : l'API peut changer entre deux versions mineures. Linux est la seule plateforme
> vérifiée ; Windows et macOS sont compilés par la CI mais pas encore essayés. Le site public suit la branche `main`
> (Cloudflare Pages) : en local, `cd site && npm ci && npm run dev`. Spécification, checklist et plan : [docs/](docs/README.md).
> Règles de travail : [CLAUDE.md](CLAUDE.md).

## Un jeu en quelques lignes

L'API simple (`oro::Game`, `oro::Scene`, un seul en-tête) : extrait de l'exemple complet,
[`tools/engine-sdk/examples/complet/src/main.cpp`](tools/engine-sdk/examples/complet/src/main.cpp) (les coupes sont
marquées `// …`). Elle est développée et testée, et publiée depuis la version 0.8.0.

```cpp
#include <orosmo/orosmo.hpp> // le seul en-tête du moteur
// …
using namespace oro; // plus de préfixe : Game, Scene, Key, Color...

int main(int argc, char **argv)
{
    auto reglages = Game::simpleSettings("Exemple Orosmo");
    reglages.theme = "themes/argile.json"; // thème de l'interface : la nuit chaude du site (défaut : dark)
    Game game(std::move(reglages), argc, argv); // argc / argv : --help, --api opengl, --headless...

    game.setWindowSize(1280, 720);
    game.setPhysicsRate(60); // rythme de fixedUpdate, sauf si une scène en demande un autre

    game.enableShadows(ShadowQuality::High); // Low, Medium, High ; le soleil projette, toutes les formes reçoivent

    game.actions().add("retour", {Key::Escape, Pad::Start});

    game.addScenes(projectScenes());

    game.setLoadingScene("chargement");

    game.addService<SauvegardeAuto>();

    game.data<Sauvegarde>().charger();

    return game.run("menu");
}
```

Les scènes, les sons, la préparation à l'avance et le rechargement en direct : les 9 étapes de l'accueil du site, et le
guide [L'API simple](site/src/content/docs/guides/application/api-simple.mdx).

## Ce que le moteur dessine aujourd'hui

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="site/src/assets/rendus/orosmo-instances-sombre-1600x900.webp">
    <img src="site/src/assets/rendus/orosmo-instances-clair-1600x900.webp" width="720" alt="Une grille de 48 par 48 colonnes et galets, dessinée en 3 appels, avec le compteur d'images du moteur.">
  </picture>
  <br><sub>Capture : 2 305 formes de l'API simple, dessinées en 3 appels (instanciation, OpenGL et Vulkan).</sub>
</p>

Ce que le moteur fait, avec les preuves : [docs/STATUS.md](docs/STATUS.md) et la checklist
[docs/02-CHECKLIST_FONCTIONNALITES.md](docs/02-CHECKLIST_FONCTIONNALITES.md) ; ce qui manque : [docs/GAPS.md](docs/GAPS.md).

## Essayer la démo (sans rien compiler)

Chaque release (à partir de celle qui suit M10 bis) porte la démo du moteur toute prête, non signée, à extraire n'importe
où : seul le pilote graphique est requis (Vulkan 1.3 par défaut, sinon OpenGL 4.3, choisi tout seul).

| Système | Archive | Lancer |
| --- | --- | --- |
| Linux x64 (glibc 2.38+, Ubuntu 24.04+) | [`orosmo-demo-linux-x64.tar.gz`](https://github.com/TimotheSandt/Orosmo/releases/latest/download/orosmo-demo-linux-x64.tar.gz) | `tar -xzf orosmo-demo-linux-x64.tar.gz && ./orosmo-demo-linux-x64/Orosmo` |
| Windows x64 | [`orosmo-demo-windows-x64.zip`](https://github.com/TimotheSandt/Orosmo/releases/latest/download/orosmo-demo-windows-x64.zip) | extraire, puis `Orosmo.exe` |

Options utiles : `--api vulkan|opengl`, `--ui off|hud|full`, `--scene default|mixed|anim|valley|valley-dusk|lighting`,
`--shadows on`, `--post full`, `--help` pour toutes ; `Échap` ouvre l'interface. Le `README.md` de l'archive donne les
touches et les pilotes ; macOS n'a pas encore d'archive (G1235). La même archive se construit depuis le dépôt :
`make demo-package` (voir [Explorer la démo](https://orosmo.gasshog.fr/demarrer/demo/)).

## Installer le SDK (écrire un jeu)

Pour écrire un jeu, il n'y a rien à compiler du moteur. L'installeur installe les paquets système (après confirmation),
l'outil `orosmo` dans `~/.orosmo/bin` (`%LOCALAPPDATA%\Orosmo\bin` sous Windows), l'ajoute au `PATH`, puis installe le
moteur précompilé de la dernière release :

```bash
curl -fsSL https://github.com/TimotheSandt/Orosmo/releases/latest/download/install.sh | sh          # Linux, macOS
```
```powershell
irm https://github.com/TimotheSandt/Orosmo/releases/latest/download/install.ps1 | iex              # Windows (PowerShell)
```

Options : `--yes` (sans questions), `--no-deps` (sans paquets système), `--version x.y.z` ; avec `curl … | sh`, elles
passent après `sh -s --`. Le plus prudent est de télécharger le script, de le lire, puis de le lancer (`sh install.sh`).
Ensuite :

```bash
orosmo init mygame && cd mygame         # config.mk nomme la version du moteur (OROSMO_VERSION) ; -C dossier : créer ailleurs (dossier créé au besoin)
orosmo run                              # compile (make debug) puis lance bin/debug/main
orosmo bake                             # cuit l'éclairage précalculé de chaque scène qui déclare un fichier (API simple)
```

Ni vcpkg ni `make install` : les bibliothèques tierces du moteur sont dans le paquet (`deps/`). Linux : glibc 2.39 ou plus
récent (Ubuntu 24.04+) ; Windows et macOS ne sont pas vérifiés ([docs/GAPS.md](docs/GAPS.md), G214 à G220). Guide complet :
[docs/USING_THE_ENGINE.md](docs/USING_THE_ENGINE.md). La suite de ce fichier concerne la compilation du dépôt du moteur.

## Prérequis

- **Compilateur** : GCC 13+ ou Clang 17+ (testé : GCC 13.3, Linux), MSVC 2022 / MinGW sous Windows.
- **Outils** : GNU Make, CMake, Rust (`cargo`, pour `tools/cui-rs` et `tools/engine-init-rs`), Python 3 (contrôles et comparaison d'images).
- **Pilotes** : OpenGL 4.3+ avec `glClipControl` (OpenGL 4.5 ou `GL_ARB_clip_control`, présent sur les pilotes actuels) ; Vulkan à
  partir de M4, couches de validation conseillées.
- **Dépendances** : glfw3, glm, stb, freetype, vulkan, shaderc, glad (v1), msdfgen, nlohmann-json (JSON), cgltf (glTF), miniaudio (son), doctest (tests) — liste dans [vcpkg.json](vcpkg.json).

## Compiler

### Linux (apt d'abord, vcpkg pour glad, glm, msdfgen, nlohmann-json et GLFW)

```bash
sudo apt install build-essential cmake cargo python3 \
    libstb-dev libshaderc-dev glslc doctest-dev libfreetype-dev \
    libvulkan-dev vulkan-validationlayers libgl-dev libx11-dev \
    autoconf autoconf-archive automake libtool \
    pkg-config libwayland-dev libxkbcommon-dev wayland-protocols libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev
# Rust : 1.85 ou plus pour make all-debug (édition 2024 de tools/cui-rs), 1.86 ou plus pour make engine-tool (idna_adapter
# de l'outil orosmo) : cargo --version. Le paquet cargo d'Ubuntu 24.04 est en 1.75 :
# dans ce cas, Rust par rustup (https://rustup.rs), comme la CI.

# glad (v1), glm (1.0.3, comme Windows et macOS), msdfgen, nlohmann-json (JSON) et GLFW (3.4 et plus : Wayland natif, X11 sinon ; le paquet apt d'Ubuntu 24.04
# est en 3.3, X11 seulement, donc XWayland sous Wayland) viennent de vcpkg, en UNE commande qui lit vcpkg.json (et
# vcpkg-configuration.json : l'overlay port de xatlas, tools/vcpkg-ports/xatlas)
sh tools/vcpkg-bootstrap.sh ~/vcpkg           # vcpkg au commit épinglé par vcpkg.json (builtin-baseline), comme la CI ;
                                         # un clone existant est mis à ce commit (git fetch + checkout)
~/vcpkg/vcpkg install                    # à la racine du dépôt

make all-debug                           # relie les paquets apt tout seul, puis moteur -> démo (debug)
```

Installation faite avant le 2026-12-11 : glm vient maintenant de vcpkg (version 1.0.3, la même que Windows et macOS) au lieu de `libglm-dev` ; le premier `make` retire l'ancien lien `vcpkg_installed/<triplet>/include/glm` vers apt et s'arrête en demandant de relancer `~/vcpkg/vcpkg install`. Si `vcpkg install` a tourné avant que ce lien soit retiré, il a noté glm comme installé sans pouvoir l'écrire : supprimez `vcpkg_installed/` (dossier généré) et relancez-le. Lancez ensuite `make fclean demo-fclean` avant de recompiler : les objets faits avec l'ancien glm ne sont pas refaits tout seuls (`libglm-dev` peut rester installé, il n'est plus lu).

Dans un terminal, `make` affiche une barre de progression (`tools/build_progress.py`) au lieu des commandes : fichiers compilés,
en cours, restants et à jour (sautés), puis un résumé ; les avertissements, erreurs et sorties des tests s'affichent au-dessus.
`make V=1 …` montre les commandes complètes ; `ORS_NO_PROGRESS=1 make …` garde l'affichage habituel. Hors terminal (CI,
redirection vers un fichier), rien ne change. Il faut Python 3 (sinon, affichage habituel).

`vcpkg.json` marque `glm`, `stb`, `freetype`, `vulkan`, `shaderc` et `doctest` en `"platform": "!linux"` (apt les fournit) ; sous Linux `vcpkg install` n'installe donc que `cgltf` et `miniaudio` (en-têtes seuls), `glad`, `msdfgen` (sans options par défaut : noyau seulement, sans skia), `nlohmann-json`, `spirv-cross`, `volk`, `vulkan-memory-allocator`, `glfw3` (avec la fonctionnalité `wayland`, A67), `ktx`, `meshoptimizer` et `xatlas`. Il les place dans `vcpkg_installed/x64-linux/`, où `tools/setup-linux-deps.sh` (lancé par `make`) ajoute les paquets apt.

`xatlas` (UV2 des lightmaps, M10 L7c-1, A138) n'est pas dans le registre vcpkg : `vcpkg-configuration.json` déclare l'**overlay port** `tools/vcpkg-ports/xatlas`, qui télécharge un commit figé de github.com/jpcy/xatlas (SHA512 vérifié) et le construit en bibliothèque statique, sur un seul thread et sans contraction FMA (déterminisme). Aucun code de xatlas n'est copié dans le dépôt ; la même commande `vcpkg install` l'installe sur toutes les plateformes.

**Version de vcpkg épinglée** : `vcpkg.json` porte `builtin-baseline` (commit `ef452ad5` de microsoft/vcpkg, 2026-12-10, celui des runs verts de la CI de la PR #114 : glad 0.1.36, GLFW 3.5.1, msdfgen 1.13.1). Toutes les versions des paquets viennent de ce commit, et la CI clone vcpkg à ce même commit (`tools/vcpkg-bootstrap.sh`, qui lit `tools/vcpkg-baseline.sh`) : les empreintes des paquets ne changent plus à chaque commit de Microsoft, donc le cache binaire de vcpkg sert d'un run à l'autre. Un clone local plus ancien que la baseline échoue (« baseline … not found ») : `sh tools/vcpkg-bootstrap.sh ~/vcpkg` le met au bon commit. Pour monter de version : changer `builtin-baseline` (un commit de microsoft/vcpkg), relancer `vcpkg install` sur les cinq triplets (la CI le fait), noter les versions.

`make clean-all` supprime `vcpkg_installed/` : relance ensuite `~/vcpkg/vcpkg install` (12 s, les archives sont en cache), `make` relie le reste.

### Windows / macOS

```bash
make install-deps-all            # vcpkg (triplets x64-mingw-static, x64-osx, arm64-osx)
make all-debug
```
(Windows : vérifié avant M00 seulement ; macOS : non vérifié, voir [docs/GAPS.md](docs/GAPS.md).)

## Lancer, tester

| Commande | Effet |
| --- | --- |
| `make run` | Construit si besoin puis lance la démo unique, avec les options de `ARGS` (`make run ARGS="--scene lighting"`) (`apps/demo/bin/<type>/` ; `Escape` ou Start à la manette ouvre/ferme l'UI, `Ctrl+F` fait défiler les niveaux du panneau de performances, `F12` ouvre les outils de debug, `F10` bascule le plein écran dans les builds debug, bouton `Quit` ou `File > Quit` pour quitter) |
| `make demo-capture` | Capture hors écran de la démo unifiée (scène 3D, thèmes `dark`/`light`/`framed`/`argile`, onglets UI) |
| `make demo-test` | Construit et lance les tests (`tests/`, doctest ; filtres : `-ts=<suite>`, `-tc=<cas>`) |
| `make demo-test SANITIZE=address,undefined` | Idem sous ASan + UBSan (arbre propre : `make fclean` avant) |
| `make demo-test-unit` / `make demo-test-gpu` | Seulement les tests sans GPU ni fenêtre / seulement l'intégration graphique (contexte OpenGL, fenêtre). `ENGINE_TEST_REQUIRE_GPU=1` : un test graphique sans pilote ni affichage échoue au lieu d'être ignoré |
| `make check` | Dépôt, couches, isolation des API (y compris GLFW et `<windows.h>`), en-têtes autonomes : **bloquant** (échoue à la première violation, comme la CI) |
| `main --api opengl --headless --capture <dossier>` | Rend 10 images à 1280x720 (options : `--ui off|hud|full`, `--hud off|fps|full|graph` (panneau de performances, défaut `full`), `--theme dark|light|framed|argile`, `--tab scene|widgets|controls|color|windows|layout|themes`, `--size WxH`, `--vsync [on|off]` (synchronisation verticale, active par défaut ; sans effet avec `--headless`), `--fps-limit N` (10 à 1000, coupe la vsync), `--direct-present on|off` (Vulkan : dessin direct dans l'image de la fenêtre, actif par défaut ; `off` revient à la copie si l'image scintille à très haute cadence sans vsync, G193), `--gpu-timings auto|on|off` (minuteries GPU : `auto`, défaut, seulement quand le panneau affiche des temps GPU, c'est-à-dire `--hud full|graph` ; les outils qui lisent les lignes `Perf: RenderGraph/...` passent `on`), `--capture-frames N`, `--hover <id>`, `--click <id>`, `--focus <id>` (focus clavier et anneau de focus, UI-09)) ; Vulkan par défaut, avec repli sur OpenGL s'il ne démarre pas ; `--backend` est un alias de `--api`, `--strict-backend` pour l'interdire |
| `python3 tools/compare_png.py A.png B.png` | Compare deux images (tolérance, budget de pixels, image de différence) |
| `python3 -m unittest discover -s tests/tools` | Tests des outils Python |
| `make debug` / `make release` | Archives du moteur dans `lib/<type>/` |
| `make all-debug` / `make all-release` | Moteur → `apps/demo/orosmo/` → démo (`apps/demo/bin/debug/main`, `apps/demo/bin/release/Orosmo`) |
| `make sync-demo` | Copie le moteur construit dans `apps/demo/orosmo/` |
| `make dist` / `make engine-tool` | Paquet du moteur (`dist/orosmo-pkg-<plateforme>.zip`, avec `deps/`) / outil `orosmo` |
| `make cui-test` | Tests du compilateur du langage d'interface (cargo test + entrées invalides de bout en bout) |
| `make exemple` / `make exemple-run ARGS="--api opengl"` | Exemple complet de l'API simple construit comme un projet d'utilisateur (`build/exemple/projet`, moteur dans `build/exemple/home`) ; seul ce qui a changé (exemple ou moteur) est refait ; en debug par défaut (outils F12), `EXEMPLE_TYPE=release` pour la version finale |
| `make addon-cost` | Compare le même effet écrit dans le moteur et en addon : image, instructions, temps (MOD-10 ; demande un GPU) |
| `make demo-package` | La démo release construite contre le paquet du moteur, comme un projet d'utilisateur, puis archivée avec `res/`, `assets/`, un README et les licences : `dist/orosmo-demo-<plateforme>.tar.gz` (Windows : `.zip`), comme la CI de release |
| `make e2e-init` | De bout en bout depuis le paquet extrait en lecture seule : `orosmo init`, compilation sans vcpkg, lancement, exemple `minimal`, CMake (BLD-02) |
| `make clean` / `make fclean` / `make demo-fclean` | Nettoyage |
| `sh tools/check-repo.sh` | Contrôle d'hygiène du dépôt (binaires, casse, CRLF) |
| `sh tools/format_sources.sh` | Formatage (`clang-format`) de tout `include/`, `src/` et `tests/` (écrit les fichiers) |
| `sh tools/format_sources.sh --check [--base <rev>] [fichiers]` | Vérifie le formatage sans rien écrire (`clang-format --dry-run --Werror` ; code 1 si un fichier est à formater, 2 si clang-format manque) ; sans `--base`, comme le job « Format » de la CI (bloquant : l'arbre est formaté par clang-format 19.1.1, G1260) ; `--base origin/dev` : seulement les lignes changées depuis `origin/dev`. Exécutable : `--clang-format <exe>` ou `CLANG_FORMAT` (la CI prend `clang-format-19`) ; Windows : `tools/format_sources.ps1 -ClangFormat <exe> -Check` (fichiers entiers) |

## Organisation

```
include/orosmo/  en-têtes publics du moteur, un dossier par module : core, platform, rhi, renderer, ui
src/          implémentations, même découpage (src/rhi/<backend>/ pour les API graphiques) ; README.md par module
apps/         demo (démo unique : scène 3D statique + vitrine complète d'orosmo::ui et des fonctionnalités moteur)
tests/        tests (doctest) et tests des outils Python (tests/tools)
shaders/      shaders GLSL (copiés vers <bin>/res/shader/)
res/          polices, thèmes, icône (copiés vers <bin>/res/)
mk/           Makefile du moteur (engine.mk) et configuration (config.mk)
tools/        précompilateur .cui (cui-rs), outil engine-init-rs, SDK (engine-sdk, dont examples/minimal/ et template/), scripts, extension VS Code
site/         site vitrine (charte Argile, M15) et documentation (Starlight) ; image Docker nginx (M14)
docs/         spécification, plan, rapports (voir docs/README.md)
```

Le moteur compile en bibliothèques statiques, une par module (`libcore.a`, `libplatform.a`, `librhi.a`, `librenderer.a`, `libassets.a`, `libanim.a`, `libscene.a`, `libui.a`, `libthirdparty.a`), distribuées dans `dist/orosmo-pkg-<plateforme>.zip` avec leurs bibliothèques tierces précompilées (`deps/`, installé par `orosmo install` dans `$OROSMO_HOME/engines/<version>`) et copiées dans `apps/demo/orosmo/` pour la démo du dépôt. *(Le code procédural `orosmo::world` / `TerrainRenderer` et les anciennes applications terrain ont été archivés dans la branche `archive/procedural-world`, décision A37.)*

## Documentation

- Vision, checklist, architecture : [docs/](docs/README.md)
- Couche graphique (RHI) : [docs/RHI.md](docs/RHI.md)
- **Utiliser le moteur depuis une release** (installation, commandes `orosmo`, paquet, projet minimal, stabilité de l'API) : [docs/USING_THE_ENGINE.md](docs/USING_THE_ENGINE.md)
- Langage d'interface : [docs/UI_LANGUAGE.md](docs/UI_LANGUAGE.md) (cible `orosmo/ui`)
- Nettoyage M00 : [docs/CLEANUP_PLAN.md](docs/CLEANUP_PLAN.md), [docs/releases/M00.md](docs/releases/M00.md)
- Site vitrine et documentation (Astro, M14 et M15) : [site/](site/README.md), charte : [site/CHARTE.md](site/CHARTE.md) ; image Docker et publication : [docs/DEPLOIEMENT_SITE.md](docs/DEPLOIEMENT_SITE.md)

## Origine et méthode de développement

Orosmo a été **commencé par son auteur, avec OpenGL**. L'auteur a utilisé l'IA dès son apparition, mais **mal** à l'époque : sans plan ni structure clairs, en lui demandant simplement « fais tel truc », tout en continuant à coder lui-même un peu. Le projet a été **mis en pause, puis arrêté**. Il a **repris récemment** et utilise désormais **Claude** (assistant de programmation d'Anthropic) **correctement** : l'auteur décide de la direction, fixe les règles (`CLAUDE.md`, `docs/`), relit et fusionne ; l'IA écrit du code et des tests, que la CI et des preuves vérifient (aucune fonctionnalité n'est déclarée « Fait » sans test ni commande de démo). Les commits écrits avec l'IA portent la ligne `Co-Authored-By`. Version longue : la page « Histoire et méthode de développement » du site ([site/src/pages/histoire.astro](site/src/pages/histoire.astro), `/histoire/`).

## Licence

[Apache-2.0](LICENSE). Les bibliothèques tierces gardent leurs propres licences.
