# M10 : éclairage avancé (`dev` → `main`, `v0.9.0`)

## Résumé

Jalon M10 de `docs/05` (plan de l'auteur du 2026-12-06, A119 à A125), développé sur `milestone/M10` un lot par PR (#81 à
#141), fusionné dans `dev` par la PR #142, puis corrigé par #143 (revues de L9 : options, minuteries GPU, `lighting_costs.py`)
et #144 (régression du changement de scène préparée, trouvée par la vérification depuis un clone propre) ; version 0.9.0 et notes
par la PR #145 (`docs/M10-release`).
Le moteur gagne les ombres des lumières ponctuelles, les lumières de surface, les réflexions écran, la pénombre variable, les
objets lumineux qui éclairent, l'éclairage global par sondes, l'éclairage précalculé (sondes cuites, lightmaps, `orosmo bake`)
et les ombres dédiées. **Chaque effet est éteint par défaut** (règle 2) : un programme qui ne l'active pas garde la même image.
Notes complètes : `docs/releases/M10.md`.

## Contenu

- **Ombres** : ponctuelles et projecteurs larges en six vues (L1), PCSS à taille de source réglable (L4, L4b), ombres
  dédiées par objet, par entité et des foules (L8, L8b, L8c).
- **Lumières de surface** : rectangle et disque par LTC dans le forward+ en grappes (L2) ; objets émissifs qui deviennent des
  lumières (L5).
- **Réflexions et éclairage global** : SSR en trois passes (L3) ; grille de sondes d'irradiance et sondes de reflet mises à
  jour au changement (L6, L6b).
- **Éclairage précalculé** : sondes cuites (L7), `orosmo bake` (L7b), lightmaps par traceur CPU avec rebonds, débruitage et
  UV2 par xatlas (L7c-1 à L7c-8), lumière cuite le long d'un chemin (L7d).
- **Démo et coûts** : `--scene lighting` où chaque effet s'éteint seul, coût GPU par passe (`tools/lighting_costs.py`) (L9).
- **CI** : vcpkg épinglé, caches par branche, tests en parallèle, Linux arm64 seulement vers `dev` et `main`, dépôts apt
  Microsoft retirés (G1150).
- **Correctif de performance (#144)** : `orosmoLightShadow`, grossie par M10 (ponctuelles, PCSS, ombres dédiées), était
  appelée à trois endroits de chaque shader d'éclairage, et le pilote la copiait à chaque appel (SPIR-V de 42 à 220 Ko). Un seul
  appel maintenant (87 Ko), images identiques à l'octet ; la première image d'une scène préparée revient de 272–488 ms à
  177–269 ms sous OpenGL (v0.8.0 : 131–175 ms ; reste G1156, G1157).
- **Site** : version 0.9.0, pages de guide, de référence et d'interne de chaque lot, journal de développement (`/journal/`).

## Identifiants

`docs/02` (169 lignes) : **Fait 70, Partiel 48, Absent 32** (avant : 68, 45, 37). REN-42 **Fait** ; REN-43 **Fait, à
valider** ; REN-09, REN-15 **Partiel** ; REN-16 **Partiel, à valider**.

## Changements incompatibles

- **vcpkg épinglé** (`builtin-baseline` `ef452ad5`) et dépendance neuve **xatlas** : un clone de vcpkg plus ancien échoue ;
  `sh tools/vcpkg-bootstrap.sh ~/vcpkg`, puis `~/vcpkg/vcpkg install`.
- `.omesh` et `.asset` en version 2 (la version 1 reste lisible).
- `rhi::kBindingsPerGroup` passe de 8 à 16 ; `renderer::resolveShadowBehavior` gagne un paramètre par défaut.
- API simple : aucun nom de 0.8.0 retiré.

## Commande de démo

```bash
make all-debug
apps/demo/bin/debug/main --scene lighting                     # touches 1 à 7 : un effet chacun
apps/demo/bin/debug/main --scene lighting --gi off            # un effet éteint seul
apps/demo/bin/debug/main --scene lighting --headless --bake-lighting \
  && apps/demo/bin/debug/main --scene lighting --baked-lighting on --gi off
make all-release                                              # binaire release, lu par lighting_costs.py
python3 tools/lighting_costs.py --runs 3 --baked --out costs.json
```

## Tests

Linux x64, Ubuntu 24.04, g++ 13.3, Intel Arc intégré (Mesa 26.1.6, Xe KMD), OpenGL 4.6 et Vulkan 1.3, depuis un **clone propre**
de `docs/M10-release` (71926349 : `dev` après #142, #143 et #144, plus la version 0.9.0), vcpkg épinglé installé par
`sh tools/vcpkg-bootstrap.sh` :

| Contrôle | Résultat |
| --- | --- |
| `make all-debug` | OK, **0 avertissement** (`-Wpedantic -Werror`) |
| `make demo-test-unit` | **785 / 785 cas**, 733 334 assertions |
| `make demo-test-gpu` | **693 / 693 cas**, 208 215 assertions (validation Vulkan et `GL_KHR_debug` à 0 dans chaque cas GPU) |
| `make check` | OK (couches, isolation des API, 176 en-têtes autonomes, calcul déterministe, jeu statique) |
| `make cui-test` | OK (18 cas d'erreur, 0 échec) |
| `python3 -m unittest discover -s tests/tools` | 63 tests OK |
| `make e2e-init` | paquet, `orosmo init`, build, cuisson (`e2e-bake` OK) ; **`e2e_simple_reload` hors limite** : 12,0 et 14,0 s (limite 5 s ; « Built in » 11 et 13 s) |

Le dépassement du rechargement vient de la charge de la machine, pas d'une régression prouvée : pendant ces deux essais, d'autres
programmes lourds tournaient (serveurs de modèles d'IA locaux, charge moyenne 9 à 11 ; compiler seul `<orosmo/orosmo.hpp>` prenait
7 à 23 s, contre 3,1 à 3,3 s sur `v0.8.0` comme sur `dev` à un moment plus calme). Sur cette même machine chargée, `v0.8.0` échoue
aussi (6,67 s, « Built in 5,1 s ») ; la limite de 5 s a été mesurée sur une machine calme (G330). **À refaire sur une machine
calme** (la CI ne vérifie qu'une limite large, `E2E_RELOAD_MAX=60`).

Avant #144, le même contrôle sur `milestone/M10` échouait sur `API-27 a heavy scene` (OpenGL, 691 / 692) : cause et correctif
dans le Résumé. CI de la PR #142 (`milestone/M10` → `dev`) : 32 contrôles verts ; CI de #143 et #144 : verts, Linux arm64
compris. ASan + UBSan : CI de chaque PR (non relancés ici).

## Non prouvé

Aucun essai visuel en fenêtre par l'auteur ; un seul GPU (Intel Arc, Mesa) ; Windows et macOS par la CI seulement ;
clang-format non lancé ; rechargement en moins de 5 s non revérifié (machine chargée, voir Tests) ; coûts mesurés sur un GPU partagé (G1127) ; réflexions `Medium` imparfaites (G1129) ; démo de
l'éclairage sans HUD (G1125) ; première image d'une scène préparée encore un peu plus lente qu'en v0.8.0 sous OpenGL (G1156 :
liaison d'un pipeline récepteur d'ombres ~33 ms contre ~10 ms ; G1157, déjà en v0.8.0 : programme PBR compilé deux fois, à la
préparation puis au premier dessin). Liste complète : `docs/GAPS.md`, G910 à G1157.

## À décider

A148 (démo par l'API simple, minuteries GPU dans `Application`) ; validation de REN-43 et REN-16 ; G1093 (sondes et
modèles sans lightmap) ; G1085 (contrôles requis d'une matrice sautée) ; G1157 (préchauffer pendant la préparation le programme
du premier dessin, ou partager un seul `PbrShaderCache` : à planifier).

🤖 Generated with [Claude Code](https://claude.com/claude-code)
