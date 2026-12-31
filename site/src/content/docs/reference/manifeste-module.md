---
title: "Manifeste d'un module (module.json)"
description: "Le format de module.json : nom, versions du moteur acceptées, dossiers de sources, de shaders et de ressources, archives précompilées, dépendances, et la commande orosmo addon check."
sidebar:
  order: 11
  label: module.json
---

Un **module** ajoute une fonction optionnelle à un jeu, par exemple un effet de rendu, sans modifier le moteur. Un **addon** est un
module distribué à part. Tous deux se décrivent dans un fichier `module.json`, à la racine de leur dossier.

:::caution[En construction]
Le format peut encore changer entre deux versions du moteur. Un module s'[installe](/reference/commande-orosmo/#addon) dans un projet, se
compile avec lui et se branche au démarrage. Un registre pour les trouver viendra avec le jalon M12.
:::

## Un manifeste complet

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
  "entry": "fog::registerModule",
  "include": ["include"],
  "sources": ["src"],
  "shaders": ["shaders"],
  "resources": ["res"],
  "dependencies": { "noise": "^1.0" }
}
```

Seules quatre clés sont obligatoires : `schema`, `name`, `version` et `engine`. Il faut aussi au moins un dossier ou une archive à
installer.

## Les clés

| Clé | Valeur |
|---|---|
| `schema` | version du format, toujours `1` |
| `name` | 2 à 64 minuscules, chiffres, `-` ou `_`, d'abord une lettre |
| `version` | version du module, `x.y.z` |
| `engine` | versions du moteur acceptées : `^0.11` accepte `0.11.x`, pas `0.12` ; `>=0.11, <0.13` accepte les deux |
| `title`, `description`, `authors`, `license`, `homepage`, `thumbnail` | fiche du module ; sans `description` ni `license`, un avertissement |
| `include` | dossiers ajoutés aux chemins d'inclusion ; placez vos en-têtes dans un sous-dossier au nom du module |
| `sources` | dossiers dont les `.cpp` et `.c` sont compilés avec le jeu |
| `shaders`, `resources` | dossiers copiés avec ceux du jeu |
| `entry` | fonction C++ [appelée au démarrage](#se-brancher-au-démarrage), dans un espace de noms |
| `libs` | archives `.a` déjà compilées, une entrée par plateforme et par type de build |
| `dependencies` | autres modules, avec leurs versions |
| `vcpkg` | paquets vcpkg nécessaires, ajoutés au jeu à l'installation (`make add-dep`) |
| `deviceFeatures` | fonctions de la carte graphique à demander : `["rayQuery"]`, son [ray tracing](/guides/avance/trace-de-rayons/) ; demandées, jamais exigées |
| `provides` | noms des plugins de rendu (`renderFeatures`) et des composants (`components`) apportés |

Une clé inconnue est refusée. Si c'est une faute de frappe, la bonne clé est proposée :

```text
error: licence: unknown key: did you mean "license"?
```

## Se brancher au démarrage

`entry` nomme une fonction que l'application appelle à sa création. Le jeu n'a rien à écrire : installer l'addon suffit.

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

- `addSceneFeature` ajoute un [plugin de rendu](/guides/avance/plugin-de-rendu/) qui modifie l'image de la scène, avant le bloom et le
  tonemapping.
- `module.onUpdate`, `onRender` et `onExit` ajoutent des rappels à côté de ceux du jeu.
- `module.addMonitor<Pluie>()` branche un `oro::Monitor` : l'addon crée, lit et modifie des objets avec l'[API simple](/guides/application/api-simple/).
- `module.shaderPath` et `resourcePath` donnent ses fichiers. Ses shaders peuvent inclure ceux du moteur.
- Un module démarre après ceux dont il dépend. S'il lui manque une capacité de la carte graphique, il rend `kUnsupported` : le jeu tourne sans
  lui, avec un avertissement.

Pour décider vous-même du moment, nommez le module dans `ApplicationSettings::manualModules`, puis appelez `app.startModule("fog")`.

## Sources ou archives

Préférez les **sources** : elles sont compilées avec le jeu, aux mêmes options que le moteur, et marchent sur toutes les plateformes.
Les **archives** servent au code fermé. Elles ne valent que pour une seule version du moteur, que `engine` doit nommer (`"=0.11.0"`).

## Partir d'un exemple

Le module [`film-grain`](https://github.com/TimotheSandt/Orosmo/tree/dev/modules/film-grain), livré avec le moteur, est un module complet et
court : un effet plein écran, son shader, sa texture, un composant pour le régler. Copiez son dossier pour écrire le vôtre.

## Vérifier un module

```bash
orosmo addon check fog          # sans argument : le dossier courant
orosmo addon check fog --json   # pour un éditeur ou une CI
```

La commande donne toutes les erreurs d'un coup et compare le manifeste aux fichiers : dossier absent ou vide, lien symbolique, nom avec
une espace, deux noms qui ne diffèrent que par la casse. Elle sort avec le code 0 si le module est bon, 1 sinon.

Détail de chaque règle :
[`docs/MODULES_AND_ADDONS.md`](https://github.com/TimotheSandt/Orosmo/blob/dev/docs/MODULES_AND_ADDONS.md).
