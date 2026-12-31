---
title: Commande orosmo
description: Toutes les commandes et options de l'outil orosmo (moteurs, projets, construction, cuisson de l'éclairage, doctor), et le format JSON de build --json.
sidebar:
  order: 2
---

`orosmo` est l'outil en ligne de commande d'Orosmo. L'installeur le place dans `$OROSMO_HOME/bin` (voir
[Installer Orosmo](/demarrer/installation/)) ; chaque [release](https://github.com/TimotheSandt/Orosmo/releases) le fournit
aussi seul (`orosmo-<plateforme>`, `.exe` sous Windows). Il est écrit en Rust : `tools/engine-init-rs/src/`. Usage pas à
pas : [Créer un projet](/demarrer/premier-projet/).

```text
Moteurs
  orosmo install [version|latest] [--force]      télécharge, vérifie (SHA256SUMS) et installe un moteur
  orosmo list                                    versions installées
  orosmo remove <version>                        supprime une version installée
  orosmo path <version>                          chemin du moteur (code 1 s'il n'est pas installé)
Projets
  orosmo init [nom] [-C dossier] [--vendor] [--template modèle] [--simple]
                                                 crée un projet (dossier/<nom>, ou le dossier lui-même sans nom) ;
                                                 installe le moteur au besoin
  orosmo template list                           modèles de départ ; * : celui d'init sans --template
  orosmo template add <nom> [projet] [--force]   enregistre un projet comme modèle
  orosmo template remove <nom>                   supprime un de vos modèles
  orosmo template set-default <nom>              modèle d'init sans --template
  orosmo update [chemin]                         passe le projet à la dernière version du moteur
  orosmo migrate [chemin]                        ancien projet avec orosmo/ -> moteur installé
  orosmo build [--release] [--json] [-C dossier] compile avec make (debug par défaut)
  orosmo build --game [--json] [-C dossier]      ne reconstruit que la bibliothèque de jeu (make game)
  orosmo build-assets [-C dossier]               compile assets/ en bin/release/assets/*.asset (toujours en release)
  orosmo run [--release] [-C dossier] [-- args]  compile, puis lance le programme
  orosmo bake [scène…] [--quality q] [--api a] [--lightmapper l] [-C dossier]
                                                 compile (debug), puis cuit l'éclairage de chaque scène qui déclare un fichier
  orosmo clean [-C dossier]                      make clean
Addons
  orosmo addon search [mots] [--registry r] [--json]   addons des registres
  orosmo addon info <[registre/]nom[@version]> [--json]   ses versions, sa licence, ses auteurs
  orosmo addon add <[registre/]nom[@version]>… [-C projet] [--force] [--registry <nom|adresse> [--key clé]]
                                                 installe des addons dans addons/ du projet, avec ce qu'ils demandent,
                                                 tous ou aucun : module du moteur, sinon registre
  orosmo addon add <dossier|zip|adresse>… [--sha256 empreinte]   de même, depuis ailleurs
  orosmo addon list [--available] [-C projet] [--json]
                                                 addons du projet, ou modules livrés avec son moteur
  orosmo addon update [nom…] [-C projet] [--force]   reprend les addons au moteur, à leur registre ou à leur adresse
  orosmo addon remove <nom> [-C projet] [--force]
  orosmo addon sync [-C projet]                  accorde orosmo.lock à addons/ après un changement à la main
  orosmo addon pack [dossier] [-o dossier] [--no-signature]   écrit orosmo-addon-<nom>-<version>.zip, pour partager un module
  orosmo addon key [new]                         votre clé d'auteur ; new : la crée
  orosmo addon check [dossier] [--json]          vérifie le module.json d'un module et ses fichiers
Registres d'addons
  orosmo registry add <nom> <adresse> --key ed25519:<hex> [--default] [--no-check]
                                                 connaît un registre (--no-signature au lieu de --key : non signé)
  orosmo registry list [--json]                  registres de cette machine
  orosmo registry check [nom] [--archives] [--json]   vérifie l'index et sa signature, et chaque archive avec --archives
  orosmo registry default <nom> | --none         registre préféré
  orosmo registry remove <nom>
  orosmo registry add official                   remet le registre officiel s'il a été retiré
Outil
  orosmo self-update [--force]                   remplace l'outil par celui de la dernière release
  orosmo doctor [--json] [--fix] [chemin]        contrôle de l'environnement
  --package <orosmo-pkg.zip>                     (install, init, update) paquet local au lieu du téléchargement
  -V, --version, version                         version de l'outil
  -h, --help, help                               usage
```

Une commande ou une option inconnue écrit l'usage (ou un message) et sort avec le code 1. Toute erreur s'écrit `error: …`
sur la sortie d'erreur et donne le code 1. `build`, `run` et `clean` sortent avec le code de `make` (ou du programme lancé) ;
`bake` avec celui de `make` si le jeu ne se construit pas, 1 si une scène échoue, 0 sinon.

## Dossier des moteurs

| Variable | Défaut | Effet |
|---|---|---|
| `OROSMO_HOME` | `~/.orosmo` (Linux, macOS), `%LOCALAPPDATA%\Orosmo` (Windows) | racine : `bin/` (l'outil) et `engines/<version>/` (un moteur par version) |

Une version s'écrit `x.y.z` ; un `v` initial est retiré (`v0.6.2` vaut `0.6.2`). Un nom qui n'est pas une version simple est
refusé (`invalid engine version`).

```bash
OROSMO_HOME=/opt/orosmo orosmo install 0.6.2   # installe dans /opt/orosmo/engines/0.6.2
```

## install

| Argument | Type | Défaut | Effet |
|---|---|---|---|
| `version` | `x.y.z` ou `latest` | `latest` | version à installer |
| `--force` | drapeau | absent | réinstalle une version déjà présente |
| `--package` | chemin | absent | installe ce paquet local : pas de réseau, pas de vérification d'empreinte ; la version vient de son fichier `VERSION` |

L'outil interroge la release (`v<version>`, ou la dernière), télécharge `orosmo-pkg-<plateforme>.zip`, vérifie son empreinte
SHA-256 contre le fichier `SHA256SUMS` de la release, l'extrait dans un dossier temporaire puis le renomme en
`engines/<version>` : une installation interrompue ne laisse pas de moteur à moitié écrit. Une release sans `SHA256SUMS`
donne un avertissement, pas une erreur. Un chemin absolu, un `..` ou une lettre de lecteur dans l'archive est refusé.

Une version déjà installée n'est pas retéléchargée (sans `--force`). Le paquet n'est pas embarqué dans l'outil : sans réseau,
`install latest` échoue, et un paquet s'installe avec `--package <zip>`. Sans `--package`, `init` et `update` utilisent alors
la plus récente version déjà installée, avec un avertissement. Un paquet sans `make/engine.mk` est refusé avant de toucher à
la version installée ; avec `--package`, un fichier `VERSION` qui contredit la version demandée aussi. Les téléchargements se
font en HTTPS seulement (redirections comprises) ; `OROSMO_DOWNLOAD_BASE` est un dossier local ou une URL `https://`.

```bash
orosmo install                # dernière release
orosmo install 0.6.2 --force  # réinstalle 0.6.2
```

## list, remove, path

`orosmo list` écrit une version par ligne et marque `(this project)` celle du `config.mk` du dossier courant.
`orosmo remove <version>` supprime `engines/<version>` sans vérifier si un projet l'utilise. `orosmo path <version>` écrit
seulement le chemin absolu du moteur (séparateurs `/`, même sous Windows) et sort avec le code 1 s'il n'est pas installé :
c'est ce qu'appelle le `Makefile` d'un projet.

```bash
cmake -S . -B build -DCMAKE_PREFIX_PATH="$(orosmo path 0.6.2)"
```

## init

| Argument | Type | Défaut | Effet |
|---|---|---|---|
| `nom` | texte | nom du dossier courant, ou du dossier `-C` | nom du projet ; le dossier `<cible>/<nom>` est créé et ne doit pas exister. Sans `nom`, le dossier cible est initialisé et donne son nom au projet. |
| `-C dossier` | chemin | dossier courant | crée ou initialise le projet dans `dossier`, comme si la commande y était lancée (sens de `git -C` et `make -C`). Le dossier est créé s'il manque, avec ses parents ; un chemin qui existe sans être un dossier est refusé. |
| `--vendor` | drapeau | absent | copie le moteur dans `orosmo/` du projet au lieu d'utiliser le moteur installé (mode d'avant la `v0.6.2`) |
| `--template` | nom | `starter`, ou celui de `orosmo template set-default` | modèle de départ, voir ci-dessous |
| `--simple` | drapeau | absent | raccourci de `--template simple` |
| `--package` | chemin | absent | paquet local au lieu de la dernière release |

| Modèle | Contenu |
|---|---|
| `minimal` | une scène dans un seul fichier, avec l'[API simple](/guides/application/api-simple/) |
| `starter` | fenêtre, renderer et logique de jeu rechargée, avec [`app::Application`](/guides/application/facade/) |
| `simple` | des scènes de l'API simple, un fichier chacune, rechargées pendant le jeu |
| `demo` | un jeu complet : menu, scènes, réglages, sons, objets en fichiers. C'est l'exemple `examples/complet` du moteur installé |
| le vôtre | un projet enregistré avec `orosmo template add` |

Le nom ne peut pas contenir `/ \ : * ? " < > |`. Le moteur est préparé d'abord (dernière version, installée si elle manque ;
hors ligne, la plus récente déjà installée) : un échec ne laisse pas de projet à moitié créé.

| Créé | Écrit à nouveau par `update` ? |
|---|---|
| `src/` (modèle de départ ; `demo` : aussi `assets/` et `res/`) | non |
| `Makefile`, `.gitignore` | oui, s'ils sont intacts ; sinon confirmation `y/N` |
| `config.mk` (avec `OROSMO_VERSION`) | `OROSMO_VERSION` et nouveaux champs seulement |
| `config.local.mk` | non (écrit une fois) |
| `orosmo/` (avec `--vendor` seulement) | oui, écrit par-dessus |

## template

`orosmo template add <nom> [projet]` (défaut : le dossier courant) copie un projet dans `$OROSMO_HOME/templates/<nom>/`. La copie prend
les sources, les ressources et les réglages, pas ce que la compilation produit (`bin/`, `obj/`, `build/`, `Generated/`,
`vcpkg_installed/`), ni `.git`, `config.local.mk` ou un moteur copié dans `orosmo/`. Modifier le projet ensuite ne change pas le modèle :
`--force` l'enregistre de nouveau. Un lien symbolique est refusé.

```bash
orosmo template add base ~/jeux/MonJeu     # enregistre MonJeu sous le nom « base »
orosmo template set-default base           # `orosmo init` part maintenant de lui
orosmo init NouveauJeu
```

Le nouveau projet reçoit son nom dans `config.mk` (`PROJECT_NAME`, `PACKAGE`) et garde **la version du moteur du modèle**, avec laquelle il
se compile ; `orosmo update` le fait avancer. Vos sources ne sont pas modifiées, sauf un texte qui contient `{{PROJECT_NAME}}`,
remplacé par le nom. Dans un dossier qui a déjà un des fichiers du modèle, `init` refuse et n'écrit rien (de même pour `demo`).

Supprimer le modèle par défaut remet `starter`. Un nom suit les mêmes règles que celui d'un
[module](/reference/manifeste-module/#les-clés).

## addon

Un addon d'un [registre](#registry) s'installe par son nom, avec ses dépendances :

```bash
orosmo addon search grain
orosmo addon add film-grain          # la plus haute version qui va avec votre moteur
orosmo addon add film-grain@1.2.0    # celle-là
orosmo addon add mine/film-grain     # depuis le registre « mine »
```

`orosmo addon add` copie aussi un ou plusieurs [modules](/reference/manifeste-module/) dans `addons/<nom>/`, depuis un dossier ou une archive
`.zip`. Gardez `addons/` et `orosmo.lock` dans le dépôt de votre jeu.

```bash
orosmo addon add ../fog noise-1.2.0.zip
orosmo addon list
orosmo addon remove fog
```

Certains modules sont livrés avec le moteur : `orosmo addon list --available` les montre, `orosmo addon add <nom>` en ajoute un.
`orosmo update` les fait suivre au nouveau moteur.

Un module est refusé si la version du moteur ne lui convient pas, s'il lui manque une dépendance, s'il apporte un plugin de rendu ou un
composant déjà apporté par un autre, ou s'il remplacerait un addon que vous avez modifié. Toutes les raisons sont données d'un coup, et rien
n'est installé. `--force` passe outre, sauf si le module lui-même est fautif.

L'addon est compilé avec le jeu à la prochaine construction ; il suffit d'inclure son en-tête. Un projet créé avant la 0.11 a d'abord besoin
d'`orosmo self-update`, puis d'`orosmo update`. Celui-ci demande avant de remplacer le `Makefile` et le garde par défaut : répondez `y`. Tout le fichier
est remplacé : si vous l'avez modifié, gardez-en une copie et remettez vos changements ensuite.

Un addon s'installe aussi depuis une adresse `https://`, écrite dans `orosmo.lock`. `--sha256` vérifie l'archive avec l'empreinte donnée par son
auteur. `orosmo addon update` reprend chaque addon à sa provenance.

```bash
orosmo addon add https://example.org/orosmo-addon-fog-1.0.0.zip --sha256 03f404…
orosmo addon update
```

Le code d'un addon tourne dans votre jeu avec tous ses droits : n'installez que ce dont vous connaissez l'auteur.

Pour partager un module, `orosmo addon pack fog` écrit une archive que `orosmo addon add` sait installer, et donne son empreinte SHA-256.

Vous pouvez modifier un addon, ou en écrire un directement dans `addons/` : `orosmo addon sync` met ensuite `orosmo.lock` d'accord.

Une clé d'auteur prouve que vos mises à jour viennent de vous. `orosmo addon key new` la crée une fois, et `pack` signe ensuite vos archives. Gardez une
copie du fichier `author.key` : sans lui, vos joueurs seront avertis que l'auteur a changé.

### Un addon est-il sûr ?

Un addon est du code qui tourne avec tous les droits de votre jeu : installez seulement ceux en qui vous avez confiance. L'outil affiche ce que le registre
en sait :

| Mention | Ce qu'elle veut dire |
| --- | --- |
| `verified` | le responsable du registre a vérifié cette version |
| `trusted author` | il fait confiance à l'auteur, sans avoir vérifié cette version |
| aucune | personne ne l'a vérifiée |

L'outil retient aussi la clé de l'auteur. Si une mise à jour n'est pas signée par la même personne, il la refuse.

## registry

Un registre est un dossier ou une adresse `https://` qui sert une liste signée d'addons. `orosmo registry add` lit cette liste et vérifie sa signature avec la clé
publique donnée ; un index changé, signé par une autre clé, ou plus ancien que le dernier vu est refusé. `check` recommence ces vérifications et sort avec le code 1
en cas de refus. La liste des registres est dans `$OROSMO_HOME/registries.json`.

Vous pouvez en connaître plusieurs. Le registre officiel sera connu d'office ; il n'est pas encore en ligne. Un nom présent dans plusieurs registres prend le
registre préféré (`default`), ou s'écrit `registre/nom`. Pour une seule commande, `--registry https://…  --key ed25519:…` suffit.

Un registre qui change de domaine l'annonce dans sa liste signée. L'outil essaie alors les deux adresses à chaque fois, puis oublie l'ancienne quand la nouvelle
marche depuis 30 jours, ou quand l'ancienne ne répond plus depuis 7 jours. Vous n'avez rien à faire.

## update

`orosmo update [chemin]` (défaut : `.`) demande un `config.mk` ou un dossier `orosmo/` (`does not look like an Orosmo project`
sinon). Il installe la dernière version si besoin, l'écrit dans `OROSMO_VERSION` et met à jour `Makefile`, `.gitignore` et
`config.mk` comme le dit le tableau de `init`. Dans un projet avec `orosmo/`, il remplace d'abord `orosmo/` par la dernière
release, et met à jour un binaire `orosmo` placé dans le projet si la release est plus récente.

## migrate

`orosmo migrate [chemin]` passe un projet qui contient `orosmo/` au moteur installé :

1. il installe la version du fichier `orosmo/VERSION`, ou la dernière si ce fichier manque ou si cette version n'est pas
   disponible ;
2. il met à jour `Makefile`, `.gitignore` et `config.mk` (`OROSMO_VERSION`) ;
3. il renomme `orosmo/` en `orosmo.old/` et lance `make debug` avec ce moteur (`ENGINE_DIR` imposé sur la ligne de commande,
   même si `config.local.mk` en fixe un autre ; un message le rappelle) ;
4. si le build réussit, il supprime `orosmo.old/`. Si une étape échoue (fichiers, renommage, lancement de `make`, build), la
   migration est annulée : `orosmo.old/` redevient `orosmo/` et `Makefile`, `.gitignore`, `config.mk`, `config.local.mk`
   reprennent leur contenu d'avant ; la commande sort avec le code de `make` (ou 1).

La commande refuse un projet sans `orosmo/`, ou qui a déjà un `orosmo.old/`.

## build, run, clean

| Option | Type | Défaut | Effet |
|---|---|---|---|
| `--release` | drapeau | absent (debug) | `make release` au lieu de `make debug` ; `--debug` revient au défaut |
| `--json` | drapeau | absent | (`build` seulement) une ligne JSON par événement, voir plus bas |
| `-C` | dossier | `.` | dossier du projet (il doit contenir un `Makefile`) |
| `--name` | texte | aucun | (`build`, `run`) nom du jeu, quand `config.mk` garde celui du modèle (voir plus bas) ; ignoré, avec une note, si le projet a déjà un nom |
| `--` | arguments | aucun | (`run` seulement) tout ce qui suit est passé au programme |

`build` lance `make -jN debug` (ou `release`), avec N le nombre de cœurs, et affiche une ligne par fichier compilé, puis les
messages du compilateur. `run` fait de même, puis lance `bin/debug/main` (ou `bin/release/<PROJECT_NAME>`) depuis le dossier
du projet. `clean` lance `make clean`. Le programme `make` est `$MAKE` s'il est défini ; sous Windows, `mingw32-make` puis
`make`.

```bash
orosmo run --release -- --headless --capture out
```

**Nom du jeu resté au modèle.** Un projet dont `config.mk` dit encore `PROJECT_NAME ?= {{PROJECT_NAME}}` (copié à la main
depuis le modèle, par exemple `apps/demo/config.mk`, au lieu de passer par `orosmo init`) donnerait un programme
`bin/release/{{PROJECT_NAME}}`. Avant de lancer `make`, `build` et `run` le voient (le nom tel que make le lit :
environnement, `config.mk`, puis `config.local.mk`) et :

- dans un terminal, demandent le nom du jeu (`Game name [<dossier>]:` ; Entrée seule garde le nom du dossier) ;
- hors terminal (CI, script), s'arrêtent avec une erreur qui donne l'option : `orosmo build --name MonJeu` ;
- remplacent alors, comme `orosmo init`, `{{PROJECT_NAME}}`, `{{PROJECT_NAME_LOWER}}` et `{{GUARD}}` dans `config.mk`,
  `config.local.mk` et les fichiers texte de `src/` (`.cpp`, `.hpp`, `.h`, `.cui`, `.md`…), et listent les fichiers
  réécrits. `{{OROSMO_VERSION}}` n'est pas touché (`orosmo update` le pose).

La démo du dépôt du moteur (`apps/demo`, dont le `config.mk` est ce modèle) n'est jamais renommée : son nom vient du
`Makefile` racine (`make all-release` → `apps/demo/bin/release/Orosmo`) ; `orosmo build -C apps/demo` le rappelle et
s'arrête.

## bake

Cuit l'[éclairage précalculé](/guides/rendu-3d/eclairage-precalcule/) (*bake*, le « Generate Lighting » d'Unity, le « Build
Lighting » d'Unreal) de toutes les scènes d'un jeu de l'[API simple](/guides/application/api-simple/) qui déclarent un fichier
(`bakedLighting("lighting/salle.oglight")`).

| Argument | Type | Défaut | Effet |
|---|---|---|---|
| `scène…` | noms | toutes les scènes | seulement ces scènes ; un nom inconnu est refusé avant toute cuisson |
| `--quality` | `low`, `medium`, `high` | `medium` | rebonds et taille des captures : 2 et 16², 4 et 32², 8 et 64² |
| `--api` | `vulkan`, `opengl` | Vulkan, repli OpenGL | API graphique du jeu pendant la cuisson |
| `--lightmapper` | `cpu`, `gpu`, `auto` | celui du jeu (`cpu` par défaut) | calcul des *lightmaps* : processeur (même fichier sur toutes les plateformes), GPU (*compute* ; proche du résultat du processeur, sans en donner les mêmes octets ; repli sur le processeur, avec un avertissement, sans *compute*), `auto` (le GPU s'il est utilisable) ; voir [Cuire sur le GPU](/guides/rendu-3d/eclairage-precalcule/#cuire-sur-le-gpu-lightmapper) |
| `-C` | dossier | `.` | dossier du projet (il doit contenir un `Makefile`) |

Étapes :

1. comme `build`, `make -jN debug` ; si le jeu ne se construit pas, rien n'est cuit et le code est celui de `make` ;
2. le jeu nomme ses scènes : `bin/debug/main --list-scenes --headless` ;
3. pour chaque scène, une exécution du jeu : `bin/debug/main --bake-scene <scène> --headless` (avec `--api`,
   `--bake-quality` et `--lightmapper`). La scène démarre à la place de la première, sa grille et ses sondes de reflet sont cuites, le fichier
   est écrit dans le dossier `assets/` du projet, puis le jeu s'arrête. Une scène qui ne déclare aucun fichier s'arrête à sa
   première image. Une scène avec une lumière sur un chemin (`setBakedPath`, *keyframed bake*, M10 L7d) écrit un fichier par
   keyframe (`salle.k0.oglight`, `salle.k1.oglight`…), chacun annoncé et montré sur sa ligne `baked`.

L'outil ne contient pas le moteur de rendu : il lance le jeu, qui cuit lui-même, et lit ce qu'il annonce sur sa sortie
standard (`ORS_PROGRESS=1`) : `@@ors scene <nom>`, `@@ors baked <ms> <fichier>` (une ligne par fichier écrit),
`@@ors bake-none <scène>`.

```text
$ orosmo bake --api vulkan
ok: 0 step(s) built, 0.9 s
bake: 3 scene(s) to look at
  baked   couloir  assets/lighting/couloir.oglight  (1.8 s bake, 4.9 s in all)
  skip    menu     no baked lighting file
  baked   salle    assets/lighting/salle.oglight  (1.4 s bake, 4.9 s in all)
bake: 2 scene(s) baked, 1 without a file, 0 failed, 17.0 s
```

| Cas | Sortie | Code |
|---|---|---|
| tout est cuit | une ligne `baked` par fichier (durée de la cuisson, durée de l'exécution) | 0 |
| aucune scène ne déclare de fichier | `bake: nothing to bake: no scene declares a baked lighting file` | 0 |
| scène nommée inconnue | `error: bake: no scene named cave (the scenes of the game: …)` | 1 |
| scène nommée sans fichier | `FAILED  menu  declares no baked lighting file` (sans nom : `skip`) | 1 |
| la cuisson d'une scène échoue | `FAILED`, son code et les dernières lignes de sa sortie ; les autres scènes sont cuites | 1 |
| le jeu ne se construit pas | messages du compilateur, `bake: the game did not build` | celui de `make` |
| jeu sans l'API simple | `the game did not list its scenes: orosmo bake needs a game of the simple API` | 1 |

Les fichiers vont dans `assets/`, comme les autres sources du projet : à versionner. `make release` (et `orosmo build-assets`)
les copie tels quels dans `bin/release/assets/`, où la version finale les lit. Recuire après chaque changement de la scène fixe
ou des lumières `Baked` et `Mixed` : le fichier ne vérifie pas qu'il correspond encore à la scène.

Limites : une exécution du jeu par scène ; vérifié sous Linux seulement (G1001 à G1004 dans
[`docs/GAPS.md`](https://github.com/TimotheSandt/Orosmo/blob/dev/docs/GAPS.md)). Un bouton « Bake » viendra dans l'éditeur (M16).

### Format de build --json

Chaque ligne de la sortie standard est un objet JSON complet ; le champ `event` donne son type. Le code de sortie est celui de
`make`.

| `event` | Champs | Sens |
|---|---|---|
| `begin` | `label`, `shown`, `target` | une étape commence : `label` (par exemple `CXX`, `LD`), fichier affiché `shown`, cible absolue `target` |
| `end` | `target` | l'étape de cette cible est finie |
| `diagnostic` | `level`, `text`, et `file`, `line`, `column`, `message` quand la ligne les contient | une ligne de sortie ; `level` vaut `error`, `warning`, `note` ou `output` |
| `done` | `code`, `compiled`, `failed`, `elapsed_ms` | dernière ligne : code de `make`, nombre d'étapes finies, fichiers en échec, durée |

Une ligne de la forme `fichier:ligne:colonne: error: message` donne `file`, `line`, `column` et `message` ; sans colonne,
`column` est absent. Une ligne `make: *** …` ou `undefined reference` a le niveau `error`. Exemple d'un build qui échoue :

```json
{"event":"begin","label":"CXX","shown":"src/main.cpp","target":"/p/obj/main.o"}
{"column":5,"event":"diagnostic","file":"src/main.cpp","level":"error","line":12,"message":"'foo' was not declared in this scope","text":"src/main.cpp:12:5: error: 'foo' was not declared in this scope"}
{"event":"diagnostic","level":"error","text":"make: *** [Makefile:40: /p/obj/main.o] Error 1"}
{"code":2,"compiled":0,"elapsed_ms":1500,"event":"done","failed":["src/main.cpp"]}
```

Les clés sont écrites dans l'ordre alphabétique ; un lecteur ne doit pas dépendre de leur ordre. Ce format est prévu pour une
future interface graphique ; il peut gagner des champs.

## self-update

`orosmo self-update [--force]` compare la version de l'outil à la dernière release ; si elle est plus récente (ou avec
`--force`), il télécharge `orosmo-<plateforme>`, vérifie son empreinte contre `SHA256SUMS`, écrit le nouveau fichier à côté
de l'outil puis le renomme. Sous Windows, l'ancien exécutable est d'abord renommé en `.old`.

## doctor

`orosmo doctor [--json] [--fix] [chemin]` : le chemin est celui du projet (défaut : `.`). Code de sortie 1 s'il y a au moins
une erreur (un prérequis obligatoire manque), 0 sinon ; les avertissements ne changent pas le code.

| Contrôle | Obligatoire | Réussi si |
|---|---|---|
| C++23 compiler | oui | `$CXX` sinon `g++` puis `clang++` ; GCC ≥ 13, Clang ≥ 17, Apple Clang ≥ 15 |
| GNU Make | oui | `make --version` répond (`$MAKE`, `mingw32-make` sous Windows) |
| Archiver (ar) | oui, sauf macOS | `ar --version` répond |
| Python 3 | non | `python3 --version` (`python` sous Windows) |
| CMake | non | `cmake --version` |
| Installed engines | non | au moins un moteur dans `$OROSMO_HOME/engines` |
| Project engine | oui, si `config.mk` a `OROSMO_VERSION` | cette version est installée |
| Orosmo SDK | oui, pour le moteur du projet | `includes/orosmo` et `lib/debug` ou `lib/release/libcore.a` |
| CUI compiler | oui, pour le moteur du projet | `tools/cui` |
| SDK dependencies | non | `deps/` (ou `vcpkg_installed/<triplet>` d'un paquet plus ancien) |
| CMake package | non | `cmake/OrosmoConfig.cmake` |
| Display server (Linux) | non | `DISPLAY` ou `WAYLAND_DISPLAY` défini |
| Vulkan runtime (Linux) | non | `vulkaninfo --summary` ou `libvulkan.so.1` présent |

Le moteur du projet est `orosmo/` s'il existe, sinon celui d'`OROSMO_VERSION`. Dans le dépôt du moteur (un `mk/engine.mk`),
`doctor` contrôle `vcpkg_installed/<triplet>` et `tools/cui`. vcpkg n'est plus contrôlé : le moteur n'en a pas besoin.

Sortie texte : une ligne `[ok]`, `[warn]` ou `[!!]` par contrôle, avec une ligne `->` d'indication, puis
`Summary: N ok, N warning(s), N error(s)`.

`--fix` détecte le gestionnaire de paquets (apt, dnf, pacman sous Linux ; Homebrew sous macOS ; MSYS2 puis winget sous
Windows), affiche la commande qui installe les paquets système du développement, et la lance seulement après une réponse `y`
tapée dans un terminal. Hors terminal, il l'affiche sans la lancer. `--fix` ne se combine pas avec `--json`.

Sortie `--json` :

```json
{
  "engineVersion": "0.6.2",
  "platform": "linux-x64",
  "vcpkgTriplet": "x64-linux",
  "ok": true,
  "checks": [
    { "name": "GNU Make", "required": true, "status": "ok", "detail": "GNU Make 4.3", "hint": null }
  ]
}
```

`status` vaut `ok`, `warn` ou `error` ; `hint` est `null` quand il n'y a rien à suggérer. Les valeurs ci-dessus sont un
exemple de forme.

## Limites

Le registre d'addons officiel n'est pas encore en ligne (jalon M12). Windows et macOS ne sont pas vérifiés (G216 dans
[`docs/GAPS.md`](https://github.com/TimotheSandt/Orosmo/blob/dev/docs/GAPS.md)). Voir [État du moteur](/projet/etat/).
