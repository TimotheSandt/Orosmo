# 06 · Flux Git et nettoyage du dépôt

Ce document dit **comment l'IA travaille avec Git** et **ce qu'elle fait en tout premier** : nettoyer le projet et le dépôt, sans perdre le code actuel ni son historique.

## 1. Branches

| Branche | Rôle | Qui y écrit |
| --- | --- | --- |
| `main` | Version validée, une par jalon terminé | **Seul l'auteur** (par merge request) |
| `dev` | Intégration : l'auteur y teste et cherche les bugs | **Seul l'auteur** (en fusionnant les PR de l'IA) |
| `milestone/<jalon>` | Jalon suivant, préparé pendant la validation du précédent | L'IA |
| `feat/<ID>-<sujet>` | Une fonctionnalité (ex. `feat/RHI-15-mrt`) | L'IA |
| `feat/<jalon>-L<n>-<sujet>` | Un lot d'un gros jalon | L'IA |
| `fix/<sujet>` | Un bug signalé par l'auteur | L'IA |
| `chore/<sujet>` | Nettoyage, build, CI, outils | L'IA |
| `docs/<sujet>` | Documentation seule | L'IA |
| `backup/<date>-<sujet>` | Sauvegarde avant une opération risquée | L'IA, jamais modifiée ensuite |

Règles :
1. **Jamais de commit direct sur `main` ni sur `dev`.** Tout passe par une branche créée depuis `dev` et une PR. L'IA ne pousse jamais directement sur `dev`, même si le compte qu'elle utilise le permet.
2. **Une branche = une fonctionnalité** (un ou quelques identifiants de la checklist qui vont ensemble). Courte durée : la PR est ouverte dès que c'est terminé et testé. **Un gros jalon est découpé en lots**, une branche et une PR par lot ; chaque lot compile, passe les tests et laisse `dev` utilisable.
3. **Jamais de `git push --force`**, jamais de `--no-verify`, jamais de suppression d'une branche non fusionnée, jamais de réécriture de l'historique de `main` ou `dev`.
4. **PR vers `dev`** : ouverte seulement quand la branche (a) compile, (b) passe tous les tests, (c) respecte la définition de « terminé » de `CLAUDE.md`, (d) a `docs/STATUS.md` à jour, (e) pour un lot d'un jalon, a ajouté ou complété **son entrée du journal de développement** du site (`site/src/content/journal/<jalon>/l<n>-<sujet>.mdx` : ce qui a changé et pourquoi ; images avant / après produites par le moteur et mesures seulement si le lot change le rendu) et mis à jour en conséquence l'entrée du jalon (`journal/<jalon>/index.mdx`, qui réécrit la synthèse de ses lots, toujours avec comparaisons d'images et chiffres) ; modèle et règles : `site/README.md`, « Journal de développement ». **Seul l'auteur la fusionne**, en merge commit pour garder la trace de la fonctionnalité. Si `dev` a avancé, l'IA met d'abord sa branche à jour (`git merge dev` dans la branche) et relance les tests.
5. **`main` ne bouge jamais par l'IA.** Quand un jalon est complet, l'IA prépare le terrain (voir §3) et **s'arrête**. L'auteur ouvre la merge request `dev` → `main`.

## 2. Commits

- Petits, un sujet à la fois, qui compilent chacun.
- Format : `type(ID): résumé à l'impératif`, avec les types `feat`, `fix`, `refactor`, `perf`, `test`, `docs`, `build`, `ci`, `chore`. Exemples : `feat(RHI-15): add multi-attachment render passes`, `fix(UI-05): report line and column of source errors`.
- Corps du message : ce qui change, pourquoi, comment c'est vérifié (commande de test).
- Les **déplacements de fichiers** (`git mv`) sont dans des commits **séparés** des modifications de contenu, pour que Git garde l'historique des fichiers.
- Pas de gros fichiers binaires, de sorties de compilation ni de données générées. Les ressources lourdes passent par Git LFS **si l'auteur l'approuve**.
- Aucun secret (clés, jetons, mots de passe) dans le dépôt, même supprimé ensuite. Si l'IA en trouve un, elle le signale tout de suite à l'auteur, sans le recopier.

## 3. Fin de jalon

**Validation du jalon.** Une fois les lots fusionnés, l'auteur teste sur `dev`. Les corrections passent par des branches `fix/<jalon>-<sujet>`, avec leur PR vers `dev`. Pendant cette période, `dev` **ne reçoit que des corrections** (sinon le jalon suivant partirait dans la PR vers `main`) ; le jalon suivant avance sur `milestone/<jalon>`.

Quand tous les identifiants du jalon sont `Fait` avec preuve, que la validation est terminée et que `dev` est vert :
1. Mettre à jour `docs/STATUS.md` et écrire `docs/releases/<jalon>.md` : ce qui est livré, comment lancer la démo, ce qui n'est pas fait et pourquoi, bugs connus. **Conclure l'entrée du jalon dans le journal de développement** du site (`site/src/content/journal/<jalon>/index.mdx`) : synthèse de tous les lots réécrite, comparaisons d'images, mesures refaites sur un GPU au repos, ce qui est livré et ce qui ne l'est pas, `etat: terminé`, et son « En bref » et son aperçu (frontmatter, repris par l'accueil de la vitrine) relus.
2. Vérifier que `dev` compile et que les tests passent **depuis un clone propre** (`git clone` dans un dossier vide, build, tests, démo).
3. Rédiger la description de la merge request (résumé, liste des identifiants, commande de démo, résultat des tests) dans `docs/releases/<jalon>-MR.md`.
   Le message de fin de jalon donne aussi la **commande exacte pour ouvrir la merge request**, prête à copier (`dev` est déjà à jour sur le serveur, puisque tout y arrive par PR) :
   ```bash
   gh pr create --draft --base main --head dev --title "<jalon> : <titre>" --body-file docs/releases/<jalon>-MR.md
   ```
4. **S'arrêter** et le dire. L'auteur teste, ouvre la merge request vers `main`, la fusionne, puis pose le tag `<jalon>` (ex. `M2`). L'IA ne pose pas ce tag.
   **Mode de fusion `dev` → `main` : « Create a merge commit », jamais « Squash and merge ».** Un squash met le jalon dans un seul commit de `main` que `dev` ne contient pas : la base commune de GitHub reste en arrière, et la merge request suivante recompte tout le jalon précédent (cela a donné 345 fichiers au lieu de 69 en M1 et bloqué la revue CodeRabbit, limitée à 300 fichiers). Si un squash a quand même eu lieu : avant de commencer le jalon suivant, l'IA fait sur `chore/sync-main-squash` `git merge -s ours origin/main` (arbre de `dev` inchangé, après avoir vérifié que `main` n'a rien que `dev` n'ait pas) puis ouvre une PR vers `dev`, que l'auteur fusionne en merge commit.

### Publier une release (SDK du moteur)

Le workflow `.github/workflows/build-engine.yml` construit l'outil `orosmo` et le paquet du moteur (`orosmo-pkg-<plateforme>.zip`) pour Windows x64, Linux x64, Linux arm64, macOS arm64 et macOS x64, puis crée la release GitHub. Il ne publie **pas** la démo.

1. **Répétition, sans rien publier** (à faire avant le premier tag, et après toute modification du workflow) :
   `gh workflow run build-engine.yml --ref main` puis `gh run watch`. Les builds tournent et déposent leurs artefacts ; aucune release n'est créée car le job `release` exige un tag. **Un push sur `main` (la fusion de la merge request) lance ce même workflow sans publier** : la répétition se fait donc d'elle-même à chaque jalon, et elle remplit le cache vcpkg de `main`, le seul qu'un tag peut lire (les caches de `dev` et des merge requests lui sont invisibles).
   Le cache vcpkg est partagé avec `ci.yml` et `cache-warmup.yml` (mêmes clés `vcpkg-archives-<triplet>-<hachage de vcpkg.json et des overlay ports>`, une entrée par version des dépendances ; vcpkg est épinglé par `builtin-baseline`) : sans lui l'installation des dépendances prend 10 à 20 minutes par plateforme, avec lui moins d'une minute.
2. **Release** : la merge request est fusionnée dans `main`, puis, sur `main` à jour :
   ```bash
   git checkout main && git pull
   git tag -a v0.1.0 -m "M1 : noyau (core)"
   git push origin v0.1.0
   ```
   Le workflow se déclenche sur les tags `v*` (un tag de jalon comme `M1` ne le déclenche pas) et **refuse un tag qui n'est pas contenu dans `main`**. Ne pas utiliser `gh release create` : le workflow crée la release lui-même.
   **Tag sur le dernier commit de `main`** (le cas normal) : le workflow **réutilise** les paquets du build de `main` fait à la
   fusion (job `reuse` : même commit, build réussi, paquets encore là, 7 jours, et même registre officiel d'addons) et publie en moins d'une minute, sans recompiler ;
   si ce build tourne encore, il l'attend (45 min au plus). Sinon (autre commit, build de `main` en échec, paquets expirés), il
   recompile les cinq plateformes, comme avant.
3. Linux est vérifié depuis un clone propre (G64). Windows et macOS ne l'ont été que par la CI de build et de tests, jamais par `engine-tool` : la répétition de l'étape 1 est leur première preuve.

## 4. Bugs signalés par l'auteur

1. L'auteur décrit le bug sur `dev`.
2. L'IA crée `fix/<sujet>` depuis `dev`, écrit **d'abord un test qui échoue** (ou une capture de référence), corrige, vérifie que le test passe, ouvre une PR vers `dev`.
3. Si le bug révèle un manque de la checklist ou de la spécification, l'IA l'écrit dans `docs/GAPS.md` ou `docs/QUESTIONS.md`.

## 5. Protections du dépôt (rulesets GitHub, réglées par l'auteur)

| Ruleset | Branche | Effet | Contournement |
| --- | --- | --- | --- |
| `main` | `main` | PR obligatoire ; ni suppression ni push forcé | aucun |
| `owner-only-merge` | `main` | seul le rôle admin met la branche à jour | admin, par PR |
| `ci-verte` | `main` | les six jobs de `ci.yml` doivent être verts | aucun |
| `dev-owner` | `dev` | les six jobs de `ci.yml` doivent être verts | admin |
| `dev-securite` | `dev` | ni suppression ni push forcé | aucun |

- `dev` n'a pas de restriction « qui peut mettre à jour » : l'auteur est le seul collaborateur, donc le seul à pouvoir fusionner, et une PR verte se fusionne sans contournement. **Avant d'ajouter un collaborateur**, ajouter la règle « Restrict updates » sur `dev`.
- Les contrôles requis portent les **noms des jobs** de `ci.yml` : renommer un job demande de mettre les rulesets à jour, sinon la PR reste en attente.
  Depuis `chore/ci-vitesse` (2026-12-11), deux contrôles requis sont des **agrégateurs** qui ne font rien eux-mêmes et ne sont verts que si leurs jobs le sont, sous le même nom qu'avant : « Linux x64 (build, tests, checks, capture) » attend « Linux x64 (build, checks, capture) », « Linux x64 (tests build) » et les parties « Linux x64 (tests, …) » ; « Linux x64 (ASan + UBSan tests) » attend « Linux x64 (ASan + UBSan build) » et les parties « Linux x64 (ASan + UBSan, …) ». L'exécutable des tests est compilé une fois par variante, publié en artefact (1 jour) et lancé par chaque partie (`.github/test-parts.json`, couverture vérifiée par `tools/check_test_parts.py`). Le job « macOS x64 (build, tests) » n'est pas requis par les rulesets et ne tourne plus sur les PR : seulement sur push `dev` et à la demande (`main` est couvert par `build-engine.yml`). Le job « Linux arm64 (build, tests) » (~35 min, le plus long) ne tourne que sur les PR vers `dev` ou `main`, sur push `dev` et à la demande (jamais sur les PR vers un jalon ; décision du 2026-12-11, G1087) ; requis par `ci-verte` sur `main`, il est donc **exécuté** (pas sauté) sur les PR vers `main`, sauf les deux exceptions qui existaient déjà pour tous les jobs : `skip` (même contenu qu'un push `dev` réussi, où arm64 a tourné) et docs seules ; une PR dont la base est changée vers `dev` ou `main` après coup garde le résultat sauté de son dernier run : la fermer puis la rouvrir (G1130) : un job sauté par sa condition compte comme réussi pour un contrôle requis (documentation GitHub, « Using conditions to control job execution »), d'où une condition sur la branche visée et non sur l'événement seul. Une PR qui ne touche que `site/`, le Markdown de `docs/` (hors `docs/BASELINE/`) ou le Markdown de la racine saute les jobs C++ : ils apparaissent « skipped », ce qui satisfait les contrôles requis.
- Les agents IA utilisent le compte de l'auteur : GitHub ne les distingue pas de lui. La règle « seul l'auteur fusionne » ne tient donc, pour eux, que par `CLAUDE.md`.
- L'IA ne modifie pas ces protections sans demande de l'auteur.

## 6. M00 · Nettoyage du projet et du dépôt (tout premier travail)

Objectif : repartir du **code actuel** et de son **historique Git**, mais rangés, structurés, reproductibles. Aucun changement de comportement. Aucune réécriture d'historique par défaut.

### Garde-fous

- **Sauvegarde d'abord** : créer le tag `pre-cleanup` et la branche `backup/<date>-pre-cleanup` sur l'état actuel, et un `git bundle` complet (`pre-cleanup.bundle`) dans un dossier hors du dépôt. Dire à l'auteur où il est.
- **Référence de comportement** : avant toute modification, builder l'état actuel, le lancer, et enregistrer captures d'écran et sorties dans `docs/BASELINE/`. Après le nettoyage, le même build doit donner le même résultat.
- **Une proposition, puis feu vert** : l'IA écrit `docs/CLEANUP_PLAN.md` (voir ci-dessous) et **attend l'accord de l'auteur** avant d'exécuter les suppressions, les déplacements et tout ce qui touche à l'historique.
- Tout se passe sur une branche `chore/cleanup-*` créée depuis la branche actuelle ; la fusion se fait dans `dev` (créée à ce moment-là), puis l'auteur décide quand `main` suit.

### Inventaire (lecture seule)

1. `git status`, branches existantes (locales et distantes), tags, taille du dépôt, plus gros objets de l'historique (`git rev-list --objects --all` + tailles).
2. `git ls-files` : fichiers suivis qui ne devraient pas l'être (sorties de compilation, binaires, `.vs/`, dossiers d'installation de vcpkg, caches, fichiers temporaires, copies de sauvegarde, `*.user`).
3. Fichiers en double, code mort, fichiers non référencés par le build, dossiers vides.
4. Noms qui ne diffèrent que par la casse, caractères non portables, chemins trop longs.
5. Fins de ligne mélangées (CRLF/LF), encodages, espaces en fin de ligne.
6. Bibliothèques tierces : ce qui est copié dans `Libraries/` (nom, version, licence), ce qui devrait venir de vcpkg ou d'un sous-module.
7. Secrets possibles (clés, jetons, chemins personnels) : recherche et rapport sans recopier les valeurs.
8. Messages de commit : conventions actuelles, présence de commits énormes ou de messages sans sens (rapport uniquement).

### Contenu de `docs/CLEANUP_PLAN.md`

- Constats (liste chiffrée avec exemples réels).
- Structure cible, **avec le plan de déplacement fichier par fichier** (ancien chemin → nouveau chemin).
- Ce qui est supprimé et pourquoi.
- Ce qui est ajouté.
- Options pour l'historique (voir plus bas) avec une recommandation.
- Risques, et comment le comportement sera vérifié.

### Structure cible (compatible avec `docs/03` §2)

```
/                          README.md, LICENSE (à décider avec l'auteur), CLAUDE.md, Makefile (ou CMakePresets.json)
.gitignore  .gitattributes  .editorconfig  .clang-format  vcpkg.json (si vcpkg)
src/                       code du moteur (rangé par module si c'est déjà le cas ; sinon regroupé, la migration en modules se fait aux jalons suivants)
include/                   en-têtes publics (si l'organisation actuelle le permet sans casser le build)
apps/                      exécutables
shaders/                   GLSL source
res/                       ressources : fonts/, textures/, models/, ui/ (fichiers du langage d'interface), themes/
tests/                     tests
tools/                     scripts de build, de vérification, générateurs
third_party/               code tiers copié, chacun avec son README (version, licence, origine) ; pas de binaires
docs/                      cette spécification, rapports, notes de version
```

Règles de migration :
- Le code existant garde son organisation tant qu'il n'y a pas de bonne raison de la changer ; l'objectif est de **ranger**, pas de refondre l'architecture (c'est le rôle des jalons M2 et suivants).
- Les dossiers `Libraries/src` et `Libraries/includes` sont clarifiés (code tiers vs code à soi) : ce qui est à l'auteur rejoint `src/` ; ce qui est tiers va dans `third_party/<nom>/` ou passe en dépendance gérée, avec la décision justifiée dans `docs/CLEANUP_PLAN.md`.
- Chaque déplacement est fait avec `git mv`, dans un commit séparé, et le build est relancé après chaque série.
- Le build (Makefile, vcpkg) est mis à jour en même temps pour que **chaque commit compile**.
- Noms de fichiers : uniformes, sans espaces, **sans deux noms ne différant que par la casse**.

### Fichiers à ajouter

| Fichier | Contenu |
| --- | --- |
| `.gitignore` | Sorties de build, caches, dossiers d'IDE locaux, `vcpkg_installed/`, journaux, fichiers générés (y compris le C++ produit par le langage d'interface si ce n'est pas versionné) |
| `.gitattributes` | Fins de ligne (`* text=auto eol=lf`, sauf scripts Windows), fichiers binaires, LFS si approuvé |
| `.editorconfig` et `.clang-format` | Style de code partagé, **adapté à la convention déjà présente** dans le code |
| `README.md` (racine) | Ce qu'est le projet, comment compiler (Linux, Windows, macOS), comment lancer, comment tester, liens vers `docs/` |
| `third_party/*/README.md` | Version, licence, origine de chaque bibliothèque copiée |
| `docs/BASELINE/` | Captures et sorties de l'application avant nettoyage |

### Historique : options (à trancher avec l'auteur)

1. **Garder l'historique tel quel (par défaut).** On range avec de nouveaux commits. Rien n'est réécrit. C'est le plus sûr.
2. **Réécrire une partie de l'historique** avec `git filter-repo`, uniquement pour retirer des fichiers énormes ou des secrets. Demande : sauvegarde en miroir, accord explicite de l'auteur, et consigne que tous les clones doivent être refaits. Jamais de push forcé sans ordre explicite.
3. **Repartir d'un historique neuf** (un seul commit initial) en gardant l'ancien dépôt en archive. À n'envisager que si l'auteur le demande clairement.

### Fin de M00

- Le build donne le même résultat que la référence (`docs/BASELINE/`) sur Linux (et Windows si vérifiable).
- `git ls-files` ne contient plus de fichiers générés ni de binaires inutiles.
- `.gitignore`, `.gitattributes`, `.editorconfig`, `.clang-format`, `README.md` racine, `third_party/` documenté.
- Branches `dev` et la branche de nettoyage créées ; la fusion se fait vers `dev`.
- `docs/releases/M00.md` écrit ; l'IA s'arrête et attend l'auteur, qui fusionne vers `main` s'il est satisfait.

L'audit de `docs/04` commence **après** M00, sur le dépôt rangé.
