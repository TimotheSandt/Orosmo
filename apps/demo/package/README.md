# Démo d'Orosmo @VERSION@ (@PLATFORM@)

La démo du moteur Orosmo (https://orosmo.gasshog.fr/), prête à lancer : rien à installer en dehors du pilote graphique.
Binaire non signé (Windows peut afficher l'avertissement SmartScreen : « Informations complémentaires », puis « Exécuter quand
même »).

*English: Orosmo engine demo. Run `@PROGRAM@` (Linux: `./@PROGRAM@`) from this folder or any other; `--help` lists the
options. Needs a GPU driver with Vulkan 1.3 or OpenGL 4.3. Escape opens the menu, Quit leaves.*

## Lancer

- Linux : `./@PROGRAM@` dans ce dossier (ou son chemin depuis ailleurs : le programme trouve `res/` et `assets/` à côté de lui).
- Windows : double-clic sur `@PROGRAM@`, ou depuis un terminal.

Le programme écrit ses messages dans le terminal d'où il est lancé (aucun fichier de journal).

## Pilotes requis

- **Vulkan 1.3** (par défaut) ; si Vulkan ne démarre pas (pas de chargeur, pas de GPU Vulkan 1.3), la raison est affichée
  et la démo passe sur **OpenGL 4.3** (avec `glClipControl` : OpenGL 4.5 ou `GL_ARB_clip_control`).
- Linux : le chargeur Vulkan du système (`libvulkan1` sous Debian / Ubuntu) et le pilote Mesa ou celui du fabricant ;
  OpenGL (`libgl1`), X11 ou Wayland. Programme construit sous Ubuntu 24.04 ; il demande la glibc 2.38 ou plus récente (Ubuntu 24.04, Debian 13, Fedora 39 et suivants).
- Windows : un pilote graphique récent (le chargeur Vulkan vient avec lui).
- `--list-apis` dit quelles API démarrent sur la machine.

## Options utiles

| Option | Effet |
|---|---|
| `--api vulkan\|opengl` | choisir l'API graphique (`--strict-backend` : pas de repli sur OpenGL) |
| `--ui off\|hud\|full` | sans interface, panneau de performances seul, ou interface complète |
| `--scene default\|mixed\|anim\|valley\|valley-dusk\|lighting` | la scène : cour (défaut), objets transparents, personnage animé et foule, vallée de jour ou au crépuscule, éclairage avancé |
| `--theme dark\|light\|framed\|argile` | thème de l'interface |
| `--shadows on`, `--post full`, `--aa taa` | ombres du soleil, post-traitements (HDR, bloom, exposition), anticrénelage |
| `--size 1600x900`, `--vsync off` | taille de la fenêtre, sans synchronisation verticale |
| `--headless --capture <dossier>` | sans fenêtre : rend quelques images, écrit `scene.png` et `ui.png`, puis quitte |
| `--help` | toutes les options |

La scène `lighting` montre l'éclairage de M10 et M10 bis : lumières de surface, ombres douces, cube qui éclaire, sondes,
reflets, boule de verre qui réfracte ce qui est derrière elle. Ses touches 1 à 7 allument et éteignent chaque effet ;
Échap quitte.

## Touches (scènes de la cour, de la vallée)

- **Échap** : ouvrir ou fermer l'interface (le bouton *Quit* quitte).
- **Clic droit maintenu** + souris : tourner la caméra ; **Z Q S D** (clavier AZERTY) : avancer, aller à gauche, reculer,
  aller à droite ; **Espace** / **Maj gauche** : monter, descendre ; **A** / **E** : plus ou moins vite.
- **Ctrl+F** : niveau suivant du panneau de performances ; **F12** : outils de debug (console, inspecteurs, profileur).

## Licences

Le moteur et la démo : Apache-2.0 (`LICENSE`). Code tiers porté dans le moteur : `THIRD_PARTY_NOTICES.md`. Bibliothèques
tierces liées dans le programme : `licenses/`. Polices : `res/fonts/` (licence SIL OFL, fichiers `OFL-*.txt`).
