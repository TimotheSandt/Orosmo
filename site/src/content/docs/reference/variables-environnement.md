---
title: Variables d'environnement
description: Variables lues par le moteur à l'exécution, par les tests et par le système de construction.
sidebar:
  order: 4
---

Ces variables se posent dans le shell avant de lancer le programme, par exemple `ENGINE_VULKAN_DEVICE=Intel apps/demo/bin/debug/main`.
Aucune n'est nécessaire en usage normal.

## Moteur (RHI)

| Variable | Valeurs | Défaut | Effet |
|---|---|---|---|
| `ENGINE_VULKAN_DEVICE` | un indice (`0`, `1`…) ou un fragment du nom du GPU | non défini | Vulkan : le GPU qui correspond est préféré. Une valeur faite seulement de chiffres est toujours un indice (`4090` désigne l'indice 4090, pas un nom qui contient `4090`) ; un fragment est cherché tel quel dans le nom (casse comprise). Si aucun GPU ne correspond, la sélection par défaut s'applique. Sans variable, un GPU discret passe avant un intégré, puis un virtuel, puis un processeur (lavapipe). Un GPU qui ne satisfait pas les prérequis (Vulkan 1.3, `dynamicRendering`, `synchronization2`, `timelineSemaphore`, `hostQueryReset`, une file graphique et compute) reste exclu. |
| `ENGINE_VULKAN_PIPELINE_CACHE_DIR` | un dossier | `<données utilisateur>/Orosmo/pipeline_cache` | Dossier du cache de pipelines Vulkan sur disque (un fichier `vulkan_<vendor>_<device>.bin` par GPU). Un cache d'un autre GPU ou d'un autre pilote est ignoré. |
| `ENGINE_VULKAN_SYNC_VALIDATION` | `0`, `n`, `N`, `f`, `F` en tête : désactivé ; toute autre valeur : activé | `DeviceDesc::syncValidation` (vrai ; la démo le met à faux quand elle se joue en fenêtre, pas pour `--headless` ; la scène `lighting` le garde aussi pour `--capture` et `--bake-lighting`) | Validation de synchronisation de la couche Vulkan, chère en temps CPU. La variable l'emporte sur le champ ; vide, elle compte comme absente. N'a d'effet que si `DeviceDesc::validation` est vrai et que la couche l'offre. |
| `ENGINE_VULKAN_THREAD_VALIDATION` | comme `ENGINE_VULKAN_SYNC_VALIDATION` | `DeviceDesc::threadValidation` (vrai ; l'application et la démo le mettent à faux en fenêtre) | Contrôle des objets Vulkan utilisés par deux fils à la fois. La variable l'emporte sur le champ. N'a d'effet que si `DeviceDesc::validation` est vrai et que la couche l'offre. |
| `ENGINE_VK_DIRECT_SWAPCHAIN` | `0` | non défini | Force la copie de l'image hors écran à la présentation au lieu du dessin direct dans l'image de la fenêtre (comparaison, contournement d'un pilote). Toute autre valeur est sans effet ; l'option `--direct-present off` de la démo agit de même. |
| `ENGINE_GL_BUFFER_STORAGE` | `0` | non défini | OpenGL : force le repli `glBufferData` + `glBufferSubData` au lieu des tampons mappés en permanence (`glBufferStorage`). Toute autre valeur est sans effet. Sert aux tests et aux mesures. |

Le dossier de données utilisateur est `$XDG_DATA_HOME` (sinon `~/.local/share`) sous Linux, `~/Library/Application Support`
sous macOS, `%APPDATA%` sous Windows. La démo y place aussi le cache SPIR-V des shaders (`Orosmo/shader_cache`).

## Tests

| Variable | Effet |
|---|---|
| `ENGINE_TEST_BACKENDS` | liste de backends (`opengl,vulkan`) : restreint ceux que les tests essaient |
| `ENGINE_TEST_REQUIRE_GPU` | si définie, non vide et différente de `0` (en CI : `1`), un backend désigné mais indisponible, ou un test de fenêtre sans affichage, échoue au lieu d'être ignoré |
| `ENGINE_TEST_WAYLAND` | sous une session Wayland qui a aussi X11 (XWayland), les tests passent par X11, comme la CI (xvfb). Définie (toute valeur), elle garde Wayland : à réserver aux tests sans fenêtre cachée, car une présentation avec vsync sur une fenêtre cachée peut y attendre sans fin (G191) |
| `DOCTEST_TRACE`, `CI` | écrit `[trace] suite :: cas` sur la sortie d'erreur au début de chaque cas |

## Construction

Ce sont des variables de `make` (ligne de commande ou environnement) ; la liste est dans
[Compiler avec Make ou CMake](/reference/construction/) : `BUILD_TYPE`, `WERROR`, `SANITIZE`, `V`, `ORS_NO_PROGRESS`,
`VCPKG`, `CXX`, `E2E_RUN_GRAPHICS`, et pour un projet `ENGINE_DIR`, `OROSMO_VERSION`, `ENGINE_GEN_DIR`.

## Outil orosmo

| Variable | Effet |
|---|---|
| `OROSMO_HOME` | racine des moteurs installés et de l'outil (`bin/`, `engines/<version>/`) ; défaut `~/.orosmo`, `%LOCALAPPDATA%\Orosmo` sous Windows. Lue par l'outil et par le `Makefile` d'un projet. |
| `CXX` | compilateur contrôlé par `orosmo doctor` (sinon `g++`, puis `clang++`) |
| `MAKE` | programme lancé par `orosmo build`, `run`, `clean`, `migrate` (sinon `make` ; sous Windows, `mingw32-make` puis `make`) |

Voir [Commande orosmo](/reference/commande-orosmo/).
