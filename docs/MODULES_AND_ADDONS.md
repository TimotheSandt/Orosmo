# Modules et addons

Un **module** ajoute une fonction optionnelle à un jeu Orosmo (effet de rendu, génération, utilitaire métier) sans toucher au
moteur. Un **addon** est un module distribué à part ; un module **livré avec le moteur** (*bundled*) a le même format. Jalon M11,
`docs/05` ; décisions : `docs/QUESTIONS.md`, A167.

**État** : un module se vérifie (L1), s'installe dans un projet (L2), se compile et se lie avec le jeu (L3), et se branche tout seul au
démarrage (L4). Il s'empaquette pour être partagé, ou se livre avec le moteur (L5) ; il s'installe aussi depuis une adresse, et se met à jour (L6).
Un registre d'addons viendra avec M12.

## Le dossier d'un module

```
fog/
  module.json              le manifeste, à la racine
  include/fog/fog.hpp      en-têtes publics, dans un sous-dossier au nom du module
  src/fog.cpp              sources, compilées avec le jeu aux mêmes options que le moteur
  shaders/fog.comp
  res/noise.png
```

## `module.json`

```json
{
  "schema": 1,
  "name": "fog",
  "version": "1.0.0",
  "engine": "^0.11",
  "title": "Volumetric fog",
  "description": "Fog lit by the sun and the lamps.",
  "authors": ["A. Developer"],
  "license": "MIT",
  "homepage": "https://example.org/fog",
  "thumbnail": "thumbnail.png",
  "entry": "fog::registerModule",
  "include": ["include"],
  "sources": ["src"],
  "shaders": ["shaders"],
  "resources": ["res"],
  "dependencies": { "noise": "^1.0" },
  "vcpkg": ["fmt"],
  "provides": { "renderFeatures": ["fog.volume"], "components": ["fog::Volume"] }
}
```

| Clé | Obligatoire | Valeur |
| --- | --- | --- |
| `schema` | oui | version du format : `1`. Un manifeste plus récent que l'outil demande `orosmo self-update` |
| `name` | oui | 2 à 64 caractères : minuscules, chiffres, `-`, `_`, d'abord une lettre. C'est le nom du dossier d'installation |
| `version` | oui | version du module, `x.y.z` ([SemVer](https://semver.org/lang/fr/)) |
| `engine` | oui | versions du moteur acceptées, règles de Cargo : `^0.11` accepte `0.11.x`, pas `0.12` ; `>=0.11, <0.13` |
| `description`, `license` | conseillés | texte court et identifiant [SPDX](https://spdx.org/licenses/) ; absents : avertissement, le registre (M12) les demandera |
| `title`, `authors`, `homepage`, `thumbnail` | non | fiche du registre ; `homepage` en `https://`, `thumbnail` en `.png`, `.jpg` ou `.webp` |
| `include` | (1) | dossiers ajoutés aux chemins d'inclusion |
| `sources` | (1) | dossiers dont tous les `.cpp` et `.c` sont compilés avec le jeu |
| `libs` | (1) | archives déjà compilées, voir plus bas |
| `shaders`, `resources` | (1) | dossiers copiés avec ceux du jeu |
| `entry` | non | fonction C++ appelée au démarrage ([Se brancher au démarrage](#se-brancher-au-démarrage)), dans un espace de noms ; demande `sources` ou `libs` |
| `dependencies` | non | autres modules, `nom: versions` |
| `vcpkg` | non | paquets vcpkg nécessaires, avec leurs fonctions : `imgui[docking-experimental]` |
| `deviceFeatures` | non | fonctions de la carte graphique à demander au démarrage : `["rayQuery"]`, son ray tracing ([Ray tracing matériel](#ray-tracing-matériel)) ; demande `entry` |
| `provides` | non | noms des plugins de rendu et des composants apportés. L'installation refuse deux modules qui annoncent le même nom |

(1) Au moins une de ces clés.

**Clé inconnue** : erreur, avec la clé la plus proche si c'est une faute de frappe (`licence` → `license`).

**Chemins** : relatifs au dossier du module, avec `/`, sans `..`, en lettres, chiffres, `.`, `_`, `-`, `+`. Les fichiers suivent la
même règle, car `make` découpe les noms aux espaces. Sont aussi refusés les liens symboliques et deux noms qui ne diffèrent que par
la casse : Windows et macOS n'en garderaient qu'un.

### Archives précompilées (`libs`)

Pour du code qu'on ne veut pas publier. Une entrée par plateforme et par type de build :

```json
"engine": "=0.11.0",
"libs": [
  { "platform": "linux-x64", "build": "debug",   "files": ["lib/linux-x64/debug/libfog.a"] },
  { "platform": "linux-x64", "build": "release", "files": ["lib/linux-x64/release/libfog.a"] }
]
```

Plateformes : `linux-x64`, `linux-arm64`, `windows-x64`, `macos-arm64`, `macos-x64`. `engine` doit nommer **une seule version** : une
archive C++ dépend de la disposition des classes du moteur, qui change d'une version à l'autre. Des sources n'ont pas ce problème.

## Vérifier un module

```bash
orosmo addon check fog          # le dossier courant sans argument
orosmo addon check fog --json   # pour un éditeur ou une CI
```

Toutes les erreurs sont données d'un coup, avec leur place (`libs[0].files[1]`, `src/my fog.cpp`). Code 0 si le module est bon, même
avec des avertissements ; 1 sinon. `--json` : `ok`, `module` (le manifeste relu), `engineCompatible` (avec la version de l'outil) et
`problems` (`level`, `place`, `message`).

## Installer dans un projet

```bash
orosmo addon add ../fog noise-1.2.0.zip   # dossiers ou archives, dans n'importe quel ordre
orosmo addon list
orosmo addon remove fog
```

- **Où** : `addons/<nom>/`, à garder dans le dépôt du jeu. Un clone se compile sans rien réinstaller.
- **Quoi** : `module.json`, les dossiers et archives qu'il nomme, et à la racine `README*`, `LICENSE*`, `COPYING*`, `NOTICE*`, `CHANGELOG*`. Le reste du
  dossier d'origine (essais, dépôt git) n'est pas copié.
- **Tout ou rien** : si un des modules donnés est refusé, aucun n'est installé. Une panne pendant l'installation (disque plein, fichier ouvert)
  remet les dossiers et le verrou comme avant.

`add` refuse, et dit pourquoi d'un seul coup :

| Refus | Avec `--force` |
| --- | --- |
| le module n'est pas valide (`orosmo addon check`) | toujours refusé |
| la version du moteur du projet ne convient pas à `engine` | installé, avec un avertissement |
| une dépendance manque ou n'a pas la bonne version ; deux modules dépendent l'un de l'autre | installé, avec un avertissement |
| deux modules apportent le même plugin de rendu ou le même composant (`provides`) | installé, avec un avertissement |
| `libs` n'a pas d'archive debug et release pour cette plateforme | installé, avec un avertissement |
| l'addon déjà là a été changé à la main : fichier modifié, ajouté ou effacé | remplacé, ses changements sont perdus |

`remove` refuse de même un addon modifié, ou dont un autre dépend.

### `orosmo.lock`

Écrit par l'outil, à garder dans le dépôt du jeu : version, provenance et empreinte SHA-256 de chaque addon. L'empreinte porte sur les noms et
les contenus ; les fins de ligne d'un texte ne comptent pas, car git les change d'une plateforme à l'autre. La provenance d'un fichier local est
son nom, jamais son chemin complet.

Les dossiers font foi, le verrou les décrit. `orosmo addon list` montre un addon modifié ou ajouté à la main ; `orosmo addon sync` accepte ces
changements. Il refuse tant que les modules ne vont pas ensemble (dépendance manquante après un `add --force`, par exemple) : installer ce qui
manque d'abord. C'est aussi la façon d'écrire un addon directement dans un jeu : créer `addons/<nom>/`, puis `sync`.

Une archive a son `module.json` à la racine, ou dans son unique dossier de tête. Un chemin qui sortirait du dossier d'installation est refusé.

## Depuis une adresse, et mise à jour

```bash
orosmo addon add https://example.org/orosmo-addon-fog-1.0.0.zip --sha256 03f404…
orosmo addon update          # tous les addons, ou ceux qu'on nomme
```

- **Adresse** : `https://` seulement. Elle est écrite dans `orosmo.lock` : une adresse avec un nom d'utilisateur ou un mot de passe est refusée.
- **Empreinte** : `--sha256` compare l'archive à l'empreinte publiée par l'auteur, donnée par `orosmo addon pack`. Sans elle, l'outil affiche celle
  de l'archive reçue. Le code d'un addon tourne dans votre jeu avec tous ses droits : n'installez que ce dont vous connaissez l'auteur.
- **Taille** : une archive de plus de 256 Mio, ou de plus de 1 Gio ou 20 000 fichiers une fois extraite, est refusée.
- **`update`** reprend chaque addon à sa provenance : son adresse, ou le moteur du projet. Une adresse sans version (« dernière version ») donne
  donc la nouvelle. Un addon venu d'un fichier local est laissé, avec un message. Les mêmes règles qu'à l'installation s'appliquent, et des
  fichiers identiques ne sont pas réécrits : rien n'est recompilé.

## Paquets vcpkg

`"vcpkg": ["fmt", "imgui[docking-experimental]"]` : `add` et `update` ajoutent au jeu ceux qui lui manquent, par `make add-dep` (`vcpkg.json`,
installation, options de liaison dans `config.mk`). Si vcpkg n'est pas là, les addons restent installés et l'outil donne la commande à
relancer. Retirer un addon ne retire pas ses paquets : le jeu peut s'en servir.

## Partager un module

```bash
orosmo addon pack fog -o dist   # dist/orosmo-addon-fog-1.0.0.zip, et son empreinte SHA-256
```

L'archive contient les fichiers du module sous un dossier de tête, et marche sur toutes les plateformes. Un module sans sources, qui n'a
d'archives `.a` que pour une plateforme, la porte dans son nom (`-linux-x64`). Les mêmes fichiers donnent toujours les mêmes octets :
l'empreinte publiée avec l'archive se vérifie. Un module fautif n'est pas empaqueté. Si vous avez une clé d'auteur (`orosmo addon key new`), l'archive
est signée : `docs/ADDON_REGISTRY.md`.

## Modules livrés avec le moteur

Un module rangé dans `modules/<nom>/` du dépôt du moteur part dans chaque release, sans rien déclarer ailleurs. Un projet l'ajoute par son nom :

```bash
orosmo addon list --available   # modules du moteur de ce projet
orosmo addon add film-grain
```

Le premier est `film-grain`, un grain de film : son dossier `modules/film-grain/` est aussi l'exemple à copier pour écrire le vôtre (shader,
texture, composant, rappel).

Un module ajouté par son nom est copié dans `addons/`, comme un addon : même format, même façon de se brancher, et un projet neuf reste générique. `orosmo update`
fait suivre ces modules au nouveau moteur, sauf ceux que vous avez changés, qu'il garde et signale ; il prévient aussi pour un addon que le
nouveau moteur ne convient plus. Un dossier ou une archive du même nom dans le dossier courant passe avant le module du moteur.

## Compiler avec le jeu

Rien à faire : `orosmo build` ou `make` compilent les addons installés avec le jeu. Le code du jeu les utilise comme une bibliothèque :

```cpp
#include <fog/fog.hpp>   // include/fog/fog.hpp de addons/fog
```

- **Sources** : compilées avec les options du moteur (`ENGINE_CXXFLAGS`) et liées en objets dans l'exécutable, en debug comme en release. Aucune
  bibliothèque dynamique entre le jeu et un addon ; la partie rechargeable du jeu (`src/game/`) l'appelle dans l'exécutable.
- **Avertissements** : affichés, jamais bloquants (pas de `-Werror`) : ils ne doivent pas arrêter un jeu qui ne fait qu'utiliser l'addon.
- **Archives** (`libs`) : liées en entier, pour qu'une fonction appelée seulement par la partie rechargeable du jeu soit bien là.
- **Shaders et ressources** : copiés dans `bin/<type>/res/addons/<nom>/shader/` et `res/addons/<nom>/res/`. Deux addons ne peuvent donc pas
  s'écraser un fichier. En release, ce dossier est vidé avant la copie des ressources du jeu : un addon retiré ne part pas avec lui, et un `res/addons/` du jeu y reste.
- **Moteur** : un addon n'en modifie aucun fichier.

`addons/addons.mk` fait le lien : `orosmo addon` l'écrit d'après les `module.json`, car GNU make ne lit pas le JSON. Il se garde dans le dépôt
du jeu, qui se compile ainsi sans l'outil. `orosmo build` et `orosmo run` le remettent à jour si un `module.json` a changé ; avec `make` seul,
un avertissement demande `orosmo addon sync` quand un addon manque ou est en trop.

Un projet créé avant la 0.11 a un `Makefile` qui ne connaît pas les addons : `orosmo addon add` prévient. Après `orosmo self-update`, `orosmo update`
demande avant de le remplacer et le garde par défaut : répondre `y`. Pour garder un `Makefile` modifié, reprendre à la main du nouveau modèle (`apps/demo/Makefile` du dépôt) `ENGINE_ADDON_OBJS`, `ENGINE_ADDON_LIBS`, `ENGINE_ADDON_DEPS`, `ENGINE_ADDON_CXXFLAGS`, `engine_clean_addons` et `engine_copy_addons`.

Un Makefile écrit à la main utilise les variables d'`engine.mk` : `ENGINE_ADDON_OBJS` (objets à lier), `ENGINE_ADDON_DEPS`
(prérequis du lien, pour refaire le programme quand un addon part), `ENGINE_ADDON_LIBS` et
`$(call engine_copy_addons,<dossier res>)`. Limites : CMake (G1503), vues `.cui` d'un addon (G1504).

## Se brancher au démarrage

`"entry": "fog::registerModule"` nomme une fonction du module. `app::Application` l'appelle à sa création : installer l'addon suffit, le jeu n'a
rien à écrire.

```cpp
#include <orosmo/app/module.hpp>

orosmo::core::Result<> fog::registerModule(orosmo::app::ModuleContext &module)
{
    auto feature = FogFeature::create(module.app().renderContext(), module.shaderPath("fog.comp"));
    if (!feature)
        return std::unexpected(feature.error());
    auto added = module.app().addSceneFeature(std::move(*feature));
    return added ? orosmo::core::Result<>() : std::unexpected(added.error());
}
```

| Point d'accroche | Pour |
| --- | --- |
| `module.app().addSceneFeature(plugin)` | un effet sur l'image de la scène, avant le bloom et le tonemapping |
| `module.app().scene().addFeature(plugin)` | tout autre plugin du renderer (`RenderFeature`) ; un effet de l'image affichée (grain) répond vrai à `staysAfterOthers` pour rester après eux, même s'ils sont refaits |
| `module.app().world().registerComponent<T>("fog.Volume")` | un composant, que le jeu emploie par son nom |
| `module.app().simulation().addSystem(...)` | un système, au pas fixe de la simulation |
| `module.onUpdate`, `onRender`, `onExit` | un rappel par image, dans la passe de la scène, à la fin ; à côté de ceux du programme |
| `module.addMonitor<Pluie>()` | des objets, des touches, une interface avec l'[API simple](#lapi-simple-dans-un-addon) |
| `module.shaderPath("fog.comp")`, `resourcePath("noise.png")` | ses fichiers ; ses shaders incluent ceux du moteur (`frame_data.glsl`, `orosmo/noise.glsl`) |

- **Ordre** : chaque module après ceux dont il dépend, avant le jeu et le premier maillage. Les rappels `onExit` vont dans l'ordre inverse.
- **Régler son plugin dans un rappel** : le chercher à chaque image, `app.scene().findFeature("fog")`, au lieu d'en garder l'adresse. Le jeu peut l'avoir
  retiré (`removeFeature`).
- **Vue de l'interface** : `setView` est refusé pendant la fonction d'entrée ; un module la pose dans `onUpdate`.
- **Capacité absente** (règle 11) : rendre `kUnsupported`. Le module est laissé de côté avec un avertissement, ceux qui en dépendent aussi, et
  le jeu tourne sans eux ; `app.moduleStarted("fog")` le dit.
- **Autre erreur** : l'application ne démarre pas, et le message nomme le module.
- **Démarrage à la main** : `ApplicationSettings::manualModules = {"fog"}`, puis `app.startModule("fog")` quand le jeu le veut. Un module qui dépend de
  `fog` doit alors y être aussi. Avec l'API simple : `auto s = oro::Game::simpleSettings("Jeu"); s.manualModules = {"fog"}; oro::Game game(s, argc, argv);`,
  puis `app().startModule("fog")` dans une scène.

`orosmo addon` écrit la liste de ces fonctions dans `addons/addons.cpp`, compilé avec le jeu ; il se garde dans le dépôt du jeu, comme
`addons.mk`. Deux modules ne peuvent pas nommer la même fonction. Aucune bibliothèque dynamique, aucune recherche par nom à l'exécution : le
coût d'un addon est celui de ces appels, une fois ou une fois par image.

## L'API simple dans un addon

Un addon peut agir sur la scène avec l'API simple (`oro::`), sans une ligne dans le jeu :

```cpp
#include <orosmo/orosmo.hpp>

struct Pluie : oro::Monitor
{
    oro::Entity goutte;
    void start() override { goutte = sphere({.position = {0.0f, 5.0f, 0.0f}, .color = oro::Color::blue}); } // créer
    void update(float dt) override
    {
        position(goutte).y -= 2.0 * dt;                      // modifier
        if (oro::Scene *scene = currentScene())
            for (const oro::ObjectInfo &objet : scene->objects()) // lire les objets du jeu
                if (objet.name == "ballon")
                    objet.entity.setPosition({0.0, 1.0, 0.0});    // et les modifier
    }
};

namespace pluie
{
orosmo::core::Result<> registerModule(orosmo::app::ModuleContext &module) { return module.addMonitor<Pluie>(); }
}
```

- Un `oro::Monitor` fait tout ce que fait une scène. Il démarre après les moniteurs du jeu, avant la première scène, passe après elle à chaque image, et
  reste quand elle change. Ce qu'il crée est à lui : `scene->objects()` ne le montre pas.
- **Fichiers de l'addon** : un constructeur `explicit Pluie(orosmo::app::ModuleContext &module)` reçoit le module, pour
  `model(module.resourcePath("goutte.glb").string())`.
- **Rechargement des scènes** (F5) : le moniteur d'un addon est dans le programme, il continue. Il ne garde donc aucune `Entity` ni adresse d'une scène
  d'une image à l'autre : il les redemande.
- **Programme sans `oro::Game`** : le moniteur ne démarre pas, un avertissement le dit. Le reste de l'addon marche.

## Ray tracing matériel

Vulkan n'allume les ray queries (les rayons calculés par la carte) qu'à la création du périphérique, avant tout addon. L'addon les demande donc dans son
manifeste : `"deviceFeatures": ["rayQuery"]`. Un jeu les demande par `game.enableHardwareRayTracing()`, ou `ApplicationSettings::hardwareRayTracing`.

C'est une demande, pas une condition : sur une carte qui ne les a pas, ou sous OpenGL, le jeu démarre et `RayTracingScene` trace par un shader de calcul.
L'addon lit `capabilities().rayQuery`, ou `RayTracingScene::mode()`. Rien d'autre ne change : aucun effet du moteur ne s'allume. Le guide du site,
« Tracé de rayons dans un plugin », montre la suite.

## Une API à soi

Les en-têtes d'`include/` sont une API que le jeu et les autres addons emploient (`#include <fog/fog.hpp>`). Un addon ajoute donc des fonctions, des
composants, une scène de base (`struct SceneVoxels : oro::Scene`), ou tout un système. Il ne change pas les fonctions du moteur : il en ajoute à côté.

## Écrire un addon de rendu

Le guide du site, « Écrire un addon de rendu » (`site/src/content/docs/guides/avance/addon-de-rendu.mdx`), suit la construction d'un monde de voxels étape
par étape et montre l'accroche du moteur pour chacune. Son exemple est livré avec le moteur : `examples/render-addon`, un paysage de colonnes fait,
trié et dessiné par la carte graphique. `orosmo addon add <moteur>/examples/render-addon` l'installe dans un projet.

## Vitesse

Un addon en sources est compilé avec les options du moteur et lié dans le programme (MOD-10). `make addon-cost` le vérifie : l'outil recopie
le bloom du moteur dans un addon, puis compare les deux dans le même programme.

| 1920×1080, Intel Arc (MTL), Mesa 26.1.6 | API | Dans le moteur | En addon | Écart (intervalle à 95 %) |
| --- | --- | ---: | ---: | ---: |
| 10 passes de l'effet, carte graphique (ms) | Vulkan | 0,670 | 0,680 | −0,005 ± 0,037 |
| | OpenGL | 0,674 | 0,671 | −0,012 ± 0,057 |
| 10 passes de l'effet, processeur (ms) | Vulkan | 0,035 | 0,035 | −0,0005 ± 0,0012 |
| | OpenGL | 0,029 | 0,029 | −0,0001 ± 0,0007 |
| travail du processeur, image entière (ms) | Vulkan | 0,221 | 0,220 | +0,001 ± 0,016 |
| | OpenGL | 0,274 | 0,271 | −0,008 ± 0,035 |

Médianes de 6 lancements de 600 images ; l'écart est la moyenne des 6 différences, pas celle des deux médianes. L'image est la même octet pour octet, et les
15 fonctions de l'effet ont les mêmes instructions. Une archive `.a` garde les options de son auteur : cette mesure ne dit rien d'elle.

Code : `tools/engine-init-rs/src/manifest.rs` (format), `addon_set.rs` (addons d'un projet) et `addon.rs` (commandes). Tests : `cargo test --manifest-path tools/Cargo.toml
-p orosmo`.
