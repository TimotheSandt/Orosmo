# Outil `orosmo`

Outil en ligne de commande d'Orosmo (Rust, paquet Cargo `orosmo`) : installe les moteurs, crée et met à jour les projets, les
construit et les lance, cuit leur éclairage, contrôle l'environnement. Référence complète : page « Commande orosmo » du site
(`site/src/content/docs/reference/commande-orosmo.md`).

## Construction et tests

```sh
make -f mk/engine.mk engine-tool                        # dist/orosmo-<plateforme>
cargo test --manifest-path tools/Cargo.toml -p orosmo   # aussi dans make cui-test
make e2e-init                                           # de bout en bout depuis le paquet ; make e2e-bake pour orosmo bake
```

## Fichiers

| Fichier | Rôle |
| --- | --- |
| `src/main.rs` | commandes (`install`, `list`, `remove`, `path`, `init`, `template`, `update`, `migrate`, `build`, `build-assets`, `run`, `bake`, `addon`, `clean`, `self-update`), usage ; `init`, `build`, `run` et leurs sœurs acceptent `-C dossier` (projet traité comme si la commande y était lancée) |
| `src/home.rs`, `src/install.rs` | dossier des moteurs (`OROSMO_HOME`), installation atomique, vérification SHA-256 |
| `src/project.rs` | `config.mk` du projet (`OROSMO_VERSION`) |
| `src/makerun.rs` | `make` avec la barre de progression (`@@ors begin` / `end`), sortie humaine ou `--json` |
| `src/bake.rs` | **M10 L7b** `orosmo bake [scène…] [--quality low\|medium\|high] [--api vulkan\|opengl] [-C dossier]` : construit le jeu (debug), lui demande ses scènes (`--list-scenes`), puis le lance une fois par scène (`--bake-scene <scène> --headless`) ; lit les lignes `@@ors scene`, `@@ors baked <ms> <fichier>`, `@@ors bake-none` (variable `ORS_PROGRESS=1`) ; code 1 si une scène échoue, 0 si rien n'est à cuire |
| `src/manifest.rs` | **M11 L1** format de `module.json` : lecture, vérification, comparaison avec les fichiers (`docs/MODULES_AND_ADDONS.md`) |
| `src/addon.rs` | **M11 L1, L2** commandes `orosmo addon check`, `add`, `list`, `remove`, `sync` |
| `src/addon_set.rs` | **M11 L2** addons d'un projet : copie dans `addons/<nom>/`, `orosmo.lock`, empreintes, dépendances, conflits, ordre |
| `src/template.rs` | **M11 L9** modèles d'`orosmo init --template` et `orosmo template list`, `add`, `remove`, `set-default` (`$OROSMO_HOME/templates/`) |
| `src/doctor.rs` | `orosmo doctor` |
| `build.rs` | gabarits embarqués (`Makefile`, `config.mk`, `src/` des modèles `minimal`, `starter` et `simple`) |

## Dépendances

`zip`, `ureq`, `serde_json`, `ring`, `semver`. Aucune bibliothèque du moteur : `orosmo bake` lance le jeu, qui cuit lui-même (règle des
couches) ; l'outil ne fait que lire ce que le jeu annonce.

## Limites

Windows et macOS non vérifiés (G216) ; `orosmo bake` : G1001 à G1004 (`docs/GAPS.md`).
