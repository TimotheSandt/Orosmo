# Modules et addons

Un **module** ajoute une fonction optionnelle à un jeu Orosmo (effet de rendu, génération, utilitaire métier) sans toucher au
moteur. Un **addon** est un module distribué à part ; un module **livré avec le moteur** (*bundled*) a le même format. Jalon M11,
`docs/05` ; décisions en attente : `docs/QUESTIONS.md`, A167.

**État** : seuls le format et sa vérification existent (`orosmo addon check`, lot L1). Installation (L2), build (L3) et points
d'accroche (L4) : à venir.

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
| `entry` | non | fonction C++ appelée au démarrage, dans un espace de noms ; demande `sources` ou `libs` |
| `dependencies` | non | autres modules, `nom: versions` |
| `vcpkg` | non | paquets vcpkg nécessaires, avec leurs fonctions : `imgui[docking-experimental]` |
| `provides` | non | noms des plugins de rendu et des composants apportés. L'installation (L2) s'en servira pour refuser deux modules qui annoncent le même nom |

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

Code : `tools/engine-init-rs/src/manifest.rs` (format) et `addon.rs` (commande). Tests : `cargo test --manifest-path tools/Cargo.toml
-p orosmo`.
