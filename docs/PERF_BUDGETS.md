# Budgets de performance (M10 bis L15)

Temps de référence de la démo et des effets de M10 et M10 bis, mesurés **au repos** sur la machine de développement. Ce sont
des **repères**, pas des seuils : aucun test n'échoue sur un temps (A139 Q21). Un chiffre qui s'écarte beaucoup d'ici après un
changement mérite un regard ; un écart de 10 à 20 % entre deux lancements est du bruit sur ce GPU intégré.

Outil : `--perf-report` de la démo (rapport JSON, `renderer::PerfReport`), mis en tableaux par `tools/perf_report.py`. Guide :
site, « Noyau › Rapport de performance et mémoire du GPU ». La CI écrit aussi ces rapports sous Mesa à chaque push sur `dev` et
`main` (section « Rapports de la CI » en fin de page), pour suivre les dérives d'un commit à l'autre.

## Machine et méthode

- **Machine** : portable, Intel Core Ultra 7 155H (9 cœurs actifs sur 22 : un P à 4,5 GHz, six E à 3,8 GHz, deux LP-E à
  2,5 GHz, réglage `powerprofiled` de la machine), GPU intégré **Intel Arc (Meteor Lake)**, Linux (Pop!\_OS 24.04, noyau
  7.2.15), **Mesa 26.1.6** : OpenGL 4.6 (iris) et Vulkan 1.4.354 (ANV). Écran 2880 × 1800, bureau COSMIC (Wayland).
- **Binaire** : release (`make all-release`, `-O3`, validation coupée), commit `6d5f15cf` (code final du lot, barrières OpenGL
  comprises ; les commits suivants ne changent que la documentation). La série « avant » de la section Gains vient du binaire
  du commit `1050232c` (même lot, sans la correction des barrières).
- **Commande** (une par scène et par API) :

  ```bash
  apps/demo/bin/release/Orosmo --headless --size 1920x1080 --api <opengl|vulkan> --strict-backend \
      --perf-report <fichier>.json --perf-frames 600 <options de la scène>
  python3 tools/perf_report.py <fichiers>.json --passes
  ```

  **1080p sans fenêtre** : l'écran est en HiDPI (une fenêtre de 1920 × 1080 points y fait plus de pixels) et, avec la vsync,
  COSMIC limite toute fenêtre vers 30 images par seconde ; le mode sans fenêtre rend exactement 1920 × 1080, sans vsync ni
  compositeur, ce qui équivaut à `--vsync off` sans dépendre du bureau.
- **Statistiques** : 600 images, les 150 premières non mesurées (préchauffage) ; **médiane** et **95e centile** (p95) des 450
  autres ; **trois lancements entrelacés** (une scène et une API après l'autre, puis on recommence), médiane des trois.
  « Passes GPU » est la somme des médianes des passes du graphe (horodatages GPU) ; « image » est la durée de l'image vue
  par le processeur, attente du GPU comprise.
- **Charge** (`/proc/loadavg`, relevée avant chaque lancement, programme mesuré compris) : 3,5 à 6,7 sur 1 minute. Bureau,
  navigateur et éditeur ouverts ; aucun autre calcul (pas de compilation ; les serveurs d'IA `ovms` et `open-webui` ne
  tournaient pas). Relevés complets : `load.log` de chaque série (hors dépôt).
- **Date** : 2026-12-12 (heure de l'Est) : scènes et effets de la cour de 18 h 43 à 19 h 00, scène `lighting` effet par effet
  ensuite ; série « avant » de 17 h 54 à 18 h 23.

## Scènes de la démo (1920 × 1080)

| Scène (options) | API | Image médiane (ms) | Image p95 (ms) | Passes GPU (ms) | Dessins | Mémoire RHI (Mio) | Passes les plus chères (GPU, ms) |
| --- | --- | ---: | ---: | ---: | ---: | ---: | --- |
| `default` (`--ui off`) | OpenGL | 0,49 | 0,58 | 0,27 | 7 | 24,0 | scene 0,27 |
| | Vulkan | 0,38 | 0,65 | 0,35 | 7 | 28,8 | scene 0,35 |
| `default` (`--ui hud`) | OpenGL | 0,72 | 1,17 | 0,56 | 12 | 27,4 | scene 0,48, ui 0,08 |
| | Vulkan | 0,50 | 0,88 | 0,43 | 12 | 32,4 | scene 0,35, ui 0,08 |
| `mixed` (`--ui off --scene mixed`) | OpenGL | 0,81 | 1,14 | 0,66 | 13 | 24,1 | scene 0,49, transparents 0,13 |
| | Vulkan | 0,47 | 0,58 | 0,43 | 13 | 28,9 | scene 0,35, transparents 0,06 |
| `valley` (`--ui off --scene valley`) | OpenGL | 1,75 | 1,89 | 1,45 | 5 | 35,1 | scene 1,45 |
| | Vulkan | 1,54 | 1,75 | 1,52 | 5 | 39,9 | scene 1,52 |
| `anim` (`--ui off --scene anim`) | OpenGL | 1,28 | 3,04 | 0,88 | 11 | 24,5 | scene 0,88 |
| | Vulkan | 1,10 | 1,23 | 0,89 | 11 | 33,3 | scene 0,89 |
| `lighting` (`--scene lighting`, tous les effets) | OpenGL | 30,52 | 37,87 | 29,88 | 710 | 229,2 | scene 22,9, post.ssr.trace 0,9, shadow.atlas 0,9 |
| | Vulkan | 28,93 | 39,60 | 28,32 | 710 | 249,2 | scene 22,7, post.ssr.trace 0,9, post.ssr.hiz 0,7 |

« Mémoire RHI » :
`Device::memoryStats().totalBytes()` à la fin (depuis M10 bis L20, le rapport donne aussi le pic du total, `memory.peakTotalBytes`,
non remesuré ici ; Vulkan : allocations VMA, alignement compris, plus l'anneau de transfert de
4 Mio ; OpenGL : tailles demandées). Répartition : la cible de rendu 1080p et sa profondeur font 23,7 Mio (OpenGL) ou 24,5 Mio
(Vulkan) dans chaque scène ; `valley` a 11,3 Mio de tampons (terrain) ; `lighting` a 217 à 227 Mio de cibles (atlas d'ombres,
captures des sondes, réflexions écran, post-traitements) et 12 à 14 Mio de textures. Sous Vulkan, l'usage de tout le
processus lu par `VK_EXT_memory_budget` est de 92 à 94 Mio pour la cour (budget du tas : 18 Gio) : blocs de VMA réservés et
non remplis, pipelines, descripteurs (G1201).

Le travail du processeur (`cpuWorkMs`, image moins attente) est dans chaque rapport ; il n'est pas reporté ici : sur ce
processeur à cœurs P et E, il varie du simple au double d'un lancement à l'autre selon le cœur choisi par le système (G1204).
Ordres de grandeur : 0,1 à 0,4 ms pour la cour, 1,1 à 1,3 ms pour `anim` (1 000 agents animés), 6 ms (Vulkan) et 10 ms
(OpenGL) pour `lighting`.

**Budgets proposés** (1080p, ce GPU) : cour sans effet ≤ 1 ms d'image ; `valley` ≤ 2 ms ; `anim` ≤ 1,5 ms d'image et ≤ 1,5 ms
de travail CPU ; `lighting` ≤ 33 ms (30 images par seconde ; 16,6 ms demanderait d'alléger la passe de scène, G1209).

## Effets de la cour (`default`, 1920 × 1080)

Même méthode, scène `default --ui off`, un effet à la fois ; « coût » : passes GPU avec l'effet moins passes GPU de la scène
seule (0,30 ms sous OpenGL, 0,35 ms sous Vulkan dans cette série). Le post-traitement complet (`--post full`) est la base des
lignes d'anticrénelage et de mise à l'échelle.

| Effet (options) | OpenGL : passes GPU (ms) | coût | Vulkan : passes GPU (ms) | coût | Mémoire RHI OpenGL / Vulkan (Mio) | Passes les plus chères (OpenGL / Vulkan, ms) |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| Ombres en cascades (`--shadows on`) | 1,90 | +1,60 | 1,59 | +1,24 | 152,0 / 165,3 | scene 1,42 / 1,19, shadow.atlas 0,48 / 0,40 |
| Ombres douces PCSS (`--shadows on --soft-shadows on`) | 2,59 | +2,30 | 1,49 | +1,14 | 152,0 / 165,3 | scene 2,16 / 1,10 |
| Ombres de contact (`--shadows on --contact-shadows on`) | 2,71 | +2,41 | 2,05 | +1,71 | 159,9 / 173,9 | scene 1,94 / 1,41, shadow.contact.depth 0,26 / 0,25 |
| Fondu des cascades (`--shadows on --cascade-blend 0.1`) | 1,93 | +1,63 | 1,64 | +1,29 | 152,0 / 165,3 | scene 1,47 / 1,25 |
| HDR et tonemapping (`--post hdr`) | 1,18 | +0,89 | 1,13 | +0,78 | 47,8 / 52,9 | post.tonemap 0,29 / 0,31, post.tonemap.copy 0,26 / 0,29 |
| Post-traitement complet (`--post full`) | 3,97 | +3,68 | 3,73 | +3,38 | 53,1 / 58,4 | post.auto-exposure 1,22 / 1,01, copies 0,3 chacune |
| FXAA (`--post full --aa fxaa`) | 4,42 | +0,45 | 4,33 | +0,60 | 53,1 / 58,4 | aa.fxaa 0,30 / 0,30 |
| SMAA (`--post full --aa smaa`) | 5,16 | +1,19 | 4,74 | +1,01 | 64,9 / 70,4 | aa.smaa.* |
| TAA (`--post full --aa taa`) | 4,62 | +0,65 | 4,47 | +0,74 | 163,8 / 170,4 | aa.taa.resolve 1,06 / 1,06 |
| FSR1 à 0,67 (`--post full --upscale fsr1 --render-scale 0.67`) | 4,82 | +0,85 | 2,47 | −1,26 | 44,1 / 49,6 | upscale 1,52 / 0,90 |
| TAAU à 0,67 (`--post full --upscale taau --render-scale 0.67`) | 6,19 | +2,22 | 3,48 | −0,25 | 95,2 / 101,3 | upscale 2,98 / 1,89 |
| TAAU à 1 (`--post full --upscale taau`) | 6,18 | +2,21 | 5,73 | +2,00 | 124,2 / 130,4 | upscale 2,19 / 2,22 |
| 64 lumières en forward (`--lights 64`) | 6,16 | +5,86 | 6,72 | +6,37 | 24,0 / 28,8 | scene 6,16 / 6,72 |
| 64 lumières en forward+ (`--lighting forwardplus --lights 64`) | 0,87 | +0,57 | 1,13 | +0,78 | 25,7 / 30,5 | scene 0,68 / 0,70, depth-prepass 0,18 / 0,24 |
| 10 000 instances, culling CPU (`--instances 10000`) | 0,77 | +0,47 | 0,86 | +0,51 | 24,5 / 33,3 | scene |
| 10 000 instances, GPU-driven (`--instances 10000 --gpu-driven on`) | 1,84 | +1,54 | 1,16 | +0,81 | 40,6 / 46,8 | gpudriven.cull 1,01 / 0,12, gpudriven.hiz 0,09 / 0,45 |

Les lignes FXAA à TAAU donnent le coût **par rapport à `--post full`** (3,97 / 3,73 ms). Sous Vulkan, FSR1 et TAAU à 0,67
rendent la scène et les post-traitements à environ 1286 × 724 : le total baisse (−1,26 et −0,25 ms) ; sous OpenGL, les passes de
mise à l'échelle coûtent plus (1,5 et 3,0 ms) et le total monte. Les durées des passes de calcul sous OpenGL (gpudriven.cull,
gpudriven.hiz, forwardplus.clusters, lu 0,00 ms dans cette série et 0,51 ms dans la précédente) sont à prendre avec réserve :
les requêtes de temps OpenGL encadrent mal un `dispatch` (G921).

**Budgets proposés** (1080p, ce GPU, en plus de la scène) : ombres en cascades ≤ 2 ms ; PCSS et ombres de contact ≤ +1 ms
chacune au-dessus des ombres ; post-traitement complet ≤ 4 ms (dont exposition automatique ≤ 1,5 ms, G1207) ; FXAA ≤ 0,5 ms,
SMAA ≤ 1,5 ms, TAA ≤ 1 ms ; FSR1 ≤ 1,5 ms et TAAU ≤ 3 ms (passe `upscale`) ; forward+ à 64 lumières ≤ 1 ms.

## Effets de l'éclairage avancé (`--scene lighting`, 1920 × 1080)

`python3 tools/lighting_costs.py --runs 3 --frames 240 --size 1920x1080` (binaire release du lot, `--gpu-timings on`, seconde
moitié des 240 images, médiane des images, médiane de trois lancements entrelacés ; 2026-12-12, 19 h 00 à 19 h 11, charge 3,8
à 5,0). Coût d'un effet : total des passes avec tous les effets moins total avec cet effet seul éteint. Pendant ces images,
l'éclairage global converge encore (les captures tournent) : c'est le cas le plus cher.

| Effet, éteint seul | Vulkan : coût (ms) | dont passe `scene` | OpenGL : coût (ms) | dont passe `scene` | Passes propres (Vulkan / OpenGL, ms) |
| --- | ---: | ---: | ---: | ---: | --- |
| Tout allumé (total des passes) | 28,68 | 23,0 | 30,56 | 23,6 | |
| Ombres des lumières ponctuelles | 2,82 | 2,55 | 2,78 | 2,32 | |
| Lumières de surface (*area lights*) | 7,53 | 7,36 | 7,92 | 7,81 | |
| Réflexions écran (SSR) | 2,58 | 0,61 | 2,66 | 0,60 | `post.ssr.trace` 0,88 / 0,95, `post.ssr.hiz` 0,71 / 0,84, `post.ssr.copy` 0,31 / 0,28 |
| Pénombre variable (PCSS) | 1,99 | 1,87 | 2,29 | 2,27 | |
| Objets lumineux qui éclairent | 9,19 | 8,98 | 9,63 | 9,42 | |
| Éclairage global par sondes (pendant la convergence) | 4,16 | 2,36 | 5,99 | 3,00 | `gi.capture` 0,43 / 0,68, `gi.project` 0,36 / 0,62, `gi.reflection.capture` 0,52 / 0,54, `gi.reflection.filter` 0,44 / 0,63 |
| Ombres dédiées | 1,21 | 1,07 | 1,44 | 1,60 | |

**Budgets proposés** (1080p, ce GPU) : passe de scène de `lighting` ≤ 24 ms ; éclairage global pendant la convergence ≤ 6 ms
(captures ≤ 1 ms) ; SSR ≤ 3 ms ; chaque ombre ≤ 3 ms. Les lumières de surface et les objets lumineux (7 à 10 ms chacun) sont
les plus chers : à surveiller (G1209).

### Après l'allègement de la passe de scène (2026-12-15, G1306)

Même machine, binaire release, sans fenêtre, tous les effets ; médiane de trois lancements entrelacés en 1080p, un seul
lancement en 2880 × 1800. Total : somme des passes GPU.

| Cas | Passe `scene` avant → après (ms) | Total avant → après (ms) |
| --- | ---: | ---: |
| Vulkan, 1920 × 1080 | 35,6 → **10,8** | 44,3 → **18,5** |
| OpenGL, 1920 × 1080 | 38,2 → **12,3** | 49,1 → **22,6** |
| Vulkan, 2880 × 1800 | 91,3 → **27,9** | 106,2 → **42,2** |
| Vulkan, 1920 × 1080, tous les effets éteints | 3,3 → **2,3** | 5,7 → **4,6** |

Le « avant » est plus haut que le tableau du 2026-12-12 (23 ms) : la fréquence du GPU dépend de la limite de puissance du
portable. Seuls des lancements entrelacés se comparent.

Coût d'un effet éteint seul (`tools/lighting_costs.py --runs 3 --frames 240 --size 1920x1080`, médianes, total des passes) :

| Effet | Vulkan (ms) | OpenGL (ms) |
| --- | ---: | ---: |
| Ombres des lumières ponctuelles | 2,67 | 2,77 |
| Lumières de surface | 1,82 | 2,39 |
| Réflexions écran (SSR) | 2,15 | 2,64 |
| Pénombre variable (PCSS) | 0,99 | 1,10 |
| Objets lumineux qui éclairent | 3,63 | 3,76 |
| Éclairage global (pendant la convergence) | 5,84 | 7,33 |
| Ombres dédiées | 0,77 | 0,93 |

En fenêtre (1430 × 1683 pixels, taille donnée par le bureau), Vulkan, `--perf-report`, panneau absent, `--vsync off` :

| Binaire | Image médiane (ms) | FPS |
| --- | ---: | ---: |
| debug, avant | 51 à 62 | 16 à 19 |
| debug, après | 26 à 30 | 34 à 39 |
| release, après | 33 à 35 | 28 à 30 |
| debug, après, `--dynamic-resolution 15` | 20,5 à 21 | 48 à 49 |
| release, après, `--dynamic-resolution 15` | 16,7 à 17 | 59 à 60 |
| debug, avant, tous les effets éteints | 8,6 | 116 |
| debug, après, tous les effets éteints | 7,6 | 132 |

Le release est ici plus lent que le debug parce que le GPU y tourne moins vite (médiane 900 MHz contre 1050 à 1100, sur 2250) ;
le pilote signale la limite de puissance de crête (`throttle/reason_pl4`). La raison de l'écart entre les deux binaires n'est pas établie.
Avec la vsync, ce bureau descend au palier du dessous : debug après, 29 FPS avec et 39 sans ; tout éteint avant, 59 et 116.

**Image** : en 1080p sous OpenGL, 59 pixels sur deux millions diffèrent de plus d'un niveau, sur le contour de la boule de verre.
Ils viennent de `area_lights.glsl` ; le disque de PCSS n'en change aucun. La nouvelle formule des arêtes (`ltcEdge`) est la plus
juste : pour des arêtes presque opposées, erreur médiane 0,23 avec l'ancienne (cosinus borné à −0,9999), 0,004 avec la
nouvelle (simple précision comparée à la double, deux millions de paires).

**Budget proposé** : passe de scène de `lighting` ≤ 13 ms en 1080p (au lieu de 24).

### Coût de chaque effet seul (2026-12-21, G1308 à G1311)

Chaque effet seul, tout le reste éteint. Release, Vulkan, 1430 × 1683, sans fenêtre, 300 images, 10e centile, meilleur de deux tours
entrelacés avant / après (script d'essai, hors du dépôt), un navigateur ouvert à côté. Pour refaire la mesure sur une version :
`python3 tools/lighting_costs.py --isolated --api vulkan --size 1430x1683 --frames 300 --runs 3` ; l'outil garde la médiane des tours,
pas le meilleur, donc des valeurs un peu plus hautes. Les postes que le lot ne touche pas varient jusqu'à 0,9 ms d'une série à l'autre : c'est le bruit.

| Effet seul | Ajouté avant (ms) | Ajouté après (ms) | Où |
| --- | ---: | ---: | --- |
| Objets lumineux qui éclairent | 4,0 | 3,3 | passe `scene` (six lumières de surface pour le cube) |
| Éclairage global (pendant la convergence) | 3,5 | 3,1 | `scene` 1,8, passes `gi.*` 1,2 |
| Lumières de surface | 2,3 | **0,5** | `scene` |
| Réflexions écran (SSR) | 2,0 | 2,8 (bruit) | `post.ssr.*` 3,0, moins sur `scene` (pré-passe de profondeur) |
| Ombres des lumières ponctuelles | 0,9 | 0,9 | `scene` |
| Ombres dédiées, ombres douces, boule de verre | 0,2 à 0,8 | dans le bruit | `scene`, `transmission.copy` pour le verre |
| Aucun effet (base) | 5,1 | 5,2 | `scene` 3,2 |
| **Tout allumé (total)** | **19,8** | **18,1** | `scene` 12,4 → 10,9 |

En fenêtre (1430 × 1683, gamescope sans affichage, `--vsync off`, deux lancements) : 36 à 37 images par seconde avant, 39 à 43 après,
**71 à 74** avec la résolution dynamique (`--dynamic-resolution 15`), que la scène allume maintenant d'office en fenêtre.

### Essai : découper le shader de la scène (2026-12-21, G1311)

Shaders modifiés à la main, moteur inchangé, rien de gardé. Vulkan, 1430 × 1683, tous les effets, passe `scene`, 10e centile de 300
images, meilleur de deux tours entrelacés. Chaque morceau seul comprend le tracé des objets et les AOV (moins de 0,9 ms).

| Passe de scène | Pleine résolution (ms) | Demi-résolution (ms) |
| --- | ---: | ---: |
| Shader actuel, d'un bloc | 12,1 à 12,6 | |
| Sans le calcul des ombres | 7,7 | |
| Sans les ombres ni l'éclairage global | 4,6 | |
| Ombres seules | 4,7 | 1,1 à 1,4 |
| Éclairage global seul | 2,5 | 0,7 |
| Sans les deux, avec l'agrandissement de deux textures (quatre voisins, poids par la profondeur) | 4,0 à 4,6 | |

- **Séparer en pleine résolution ne rapporte rien** : 7,7 + 4,7 = 12,4 ms. Les morceaux seuls ne passent pas non plus en SIMD16.
- **À demi-résolution**, estimation par addition : 4,0 à 4,6 + 1,1 à 1,4 + 0,7, soit environ 6 ms au lieu de 12, et environ 14 ms de GPU
  par image au lieu de 20.
- **Image** (simulée : quatre calculs aux centres des pixels de demi-résolution, sur le plan de la surface, puis interpolés) :
  éclairage global, 32 pixels sur 2,4 millions au-delà d'un niveau (5/255 au plus) ; ombres, 0,08 % au-delà de 8 niveaux (43/255 au plus),
  dans les pénombres et au pied des objets.
- Non mesuré : les fuites aux silhouettes (la simulation reste sur la même surface), la caméra en mouvement, OpenGL.

### Éclairage à demi-résolution (2026-12-21, G1312)

Scène `lighting`, tous les effets, release, 1430 × 1683. Sans fenêtre : somme des passes GPU, 10e centile de 300 images, meilleur de deux
tours entrelacés (un seul sous OpenGL). En fenêtre : gamescope sans affichage, `--vsync off`, pleine résolution, trois lancements.

| | Tout par pixel | Éclairage global à demi-résolution | Et les ombres (G1314) |
| --- | ---: | ---: | ---: |
| Vulkan, passe `scene` | 12,9 ms | 10,1 ms | 6,5 ms |
| Vulkan, total | 20,6 ms | 18,6 ms | **16,2 ms** |
| OpenGL, total | 25,0 ms | 24,2 ms | 21,4 ms |
| Vulkan, en fenêtre | 38 à 39 images/s | 41 à 42 images/s | **47 à 48 images/s** |

Bords rapides (`--half-exact-edges off`, G1315 ; autre série, quatre tours, médianes) : passe `scene` 7,3 → 6,3 ms, total 17,9 → 16,9 ms, en
fenêtre 48 à 54 → 51 à 52 images/s ; 0,08 % des pixels au-delà de 8 niveaux au lieu de 0,04 %, 39/255 au plus.

Passes ajoutées (Vulkan) : `half.guide` 0,15 ms, `gi.half` 0,57 ms, `shadow.half` 1,1 ms. L'essai de G1311 annonçait plus : il ne comptait ni les bords refaits en
entier (environ 3 % des pixels), ni la recherche des voisins de la même surface. Image : éclairage global,
9 pixels sur 2,4 millions au-delà d'un niveau, 2/255 au plus ; avec les ombres, 0,04 % au-delà de 8 niveaux, 30/255 au plus, dans les
pénombres.

### Lecture des ombres (2026-12-22, G1316, G1317)

Scène `lighting`, tous les effets, release, 1430 × 1683, Vulkan, sans fenêtre : 10e centile de 300 images, médiane de trois tours entrelacés.
La machine était partagée et la fréquence du GPU changeait d'un tour à l'autre : chaque passe est divisée par une passe témoin du même
lancement (`post.bloom.composite`), ramenée à 0,37 ms. À comparer entre colonnes, pas avec les tableaux précédents.

| | Avant | Après |
| --- | ---: | ---: |
| `shadow.half` | 1,33 ms | 0,60 ms |
| `shadow.atlas` (rien ne bouge) | 0,33 ms | 0 |
| `scene` | 7,52 ms | 6,96 ms |
| Total | 18,4 ms | **16,6 ms** (−9 %) |
| Ombres par pixel (`--half-shadows off`, deux tours) : `scene` | 10,9 ms | 9,0 ms |
| PCF par pixel (`--half-shadows off --soft-shadows off`, deux tours) : `scene` | 9,4 ms | 8,7 ms |

Compilateur Intel (Mesa 26.1.6) : `shadow_half.comp` 3 868 instructions et 62 boucles en SIMD8 → 790 et 6 en SIMD16 ; `mesh.frag` 6 194 et 69
→ 3 108 et 14, toujours en SIMD8 (G1311).

Essais non gardés : lire le repère à demi-résolution au lieu de la profondeur pleine (−0,03 ms) ; ne plus lire le tampon des lumières
dans « shadow.half » (dans le bruit) ; moyenne des bloqueurs en distance, comme avant (image à 1/255 près, mais « shadow.half » +0,3 ms).

### Ombres de contact et lumières à ombre (2026-12-23, G1450, G1451, G1453)

Banc : une pièce, neuf blocs, soleil et ombres douces à demi-résolution, plus l'effet nommé ; release, 1430 × 1683, Vulkan, sans fenêtre, 10e
centile, médiane de deux tours entrelacés. La fréquence du GPU changeait d'un lancement à l'autre (machine partagée) : chaque temps est rapporté
à une passe témoin du même lancement (`post.tonemap`, 0,22 ms au repos). À comparer entre colonnes. Images identiques à l'octet partout
(ombres de contact avec le TAA : 117 pixels sur 800 000 au-delà d'un niveau, 14/255 au plus).

| Ajouté à la pièce | Image entière, avant | Après | | Passes concernées |
| --- | ---: | ---: | ---: | --- |
| Ombres de contact | 4,43 ms | **3,21 ms** | −28 % | `scene` 2,62 → 1,21, recopie de la profondeur 0,29 → 0, `shadow.contact*` 0 → 0,47 |
| Ombres de contact, 100 cubes | 5,17 ms | **3,93 ms** | −24 % | `scene` 3,23 → 1,43, recopie 0,29 → 0, `shadow.contact*` 0 → 0,93 |
| 1 lampe ponctuelle à ombre | 3,19 ms | 3,03 ms | −5 % | `shadow.half` 0,62 → 0,43 |
| 4 lampes ponctuelles à ombre | 4,90 ms | **4,33 ms** | −12 % | `shadow.half` 1,11 → 0,52 |
| 2 projecteurs à ombre | 2,79 ms | 2,62 ms | −6 % | `shadow.half` 0,54 → 0,37 |
| 8 projecteurs à ombre | 5,01 ms | 4,79 et 5,57 ms | bruit | `shadow.half` 0,64 → 0,43 ; cinq projecteurs restent calculés dans la scène |
| 2 lampes de surface à ombre | 2,87 ms | 2,65 ms | −8 % | `shadow.half` 0,61 → 0,38 |
| 8 lampes de surface à ombre | 6,07 ms | 5,68 ms | −6 % | `shadow.half` 0,74 → 0,40 |
| 1 lampe ponctuelle qui bouge, 1 000 cubes | 4,85 à 5,93 ms | 4,40 à 4,59 ms | −10 % environ | `shadow.half` 0,73 → 0,47, `shadow.atlas` 0,17 → 0,13, 1 129 → 576 appels de dessin dans les ombres |
| Rien (contrôle) | 2,17 à 2,46 ms | 2,20 ms | bruit | |

Essais non gardés (ombres de contact, 100 cubes, coût des passes de contact rapporté au témoin) : carrés de 8 pixels au lieu de 16 (0,88 contre
0,93, dans le bruit, et plus cher sur un sol nu) ; second test pour chaque bloc de 2 × 2 pixels (−3 %) ; marche limitée aux pas où un
objet peut se trouver (aucun effet). Boucle des vues : rejet avant les autres calculs (G1452), `shadow.half` 30 % plus lent.

### Sondes de l'éclairage global (2026-12-22, G1330 à G1332)

Même scène et même taille, Vulkan, trois tours entrelacés, médianes ; chaque passe est rapportée à `post.bloom.composite` du même lancement
(0,35 ms au repos), parce que la fréquence du GPU changeait d'un lancement à l'autre (autres travaux sur la machine).

| Passe | Avant | Après | |
| --- | ---: | ---: | --- |
| `gi.half` (toujours) | 0,62 ms | **0,37 ms** | plus de reste de division entière par sonde, boucle déroulée |
| `scene` (toujours) | 6,80 ms | 6,62 ms | même lecture dans les matériaux ; à la limite du bruit (6,55 à 6,82) |
| `gi.project` (convergence) | 0,43 ms | **0,10 ms** | texels hors du lobe écartés avant la lecture, 69 tâches au lieu de 101 |
| `gi.reflection.filter` (convergence) | 0,48 ms | 0,35 ms | une image sur huit au lieu de chacune |
| `gi.reflection.capture` (convergence) | 0,40 ms | 0,38 ms | une image sur huit au lieu de chacune |
| Images avant le repos des sondes, au lancement | 3 890 | **432** | image à 1/255 de l'ancienne |
| Images avant le repos, après un changement | 3 890 | **756** | même pas au départ, plus de traîne |

Fondu d'un changement (lampe et néon éteints d'un coup, 640 × 400), écart moyen à l'image finale sur 255, avant → après : 2,49 → 2,44 après 30 images,
2,35 → 2,27 après 60, 2,06 → 1,90 après 120, 1,34 → 0,78 après 378, 0,76 → 0 après 756.

### Post-traitements, copies et transmission (2026-12-22, G1340 à G1346)

Scène `lighting`, tous les effets, release, 1430 × 1683, sans fenêtre, 10e centile GPU de 300 images, tours entrelacés, machine partagée :
la fréquence du GPU change d'un lancement à l'autre. Les totaux sont donc rapportés à la passe `scene`, que le lot ne touche pas, puis
ramenés à une passe `scene` de 6,3 ms.

| | Avant | Après |
| --- | ---: | ---: |
| Vulkan, total / `scene` (médiane de quatre tours) | 2,52 | **2,20** |
| Vulkan, total pour `scene` = 6,3 ms | 15,9 ms | **13,9 ms** |
| OpenGL, total / `scene` (deux tours) | 2,49 | **2,35** |
| `transmission.copy` | 0,50 ms | 0,14 ms |
| `post.ssr.copy`, `post.tonemap.copy` | 0,24 ms chacune | absentes |
| `post.bloom.composite` | 0,30 ms | dans `post.tonemap` (0,24 ms, inchangée) |
| `upscale` à l'échelle 1 | 0,18 ms | absente (le tonemapping écrit la sortie) |

Les barrières Vulkan limitées aux images (G1342) comptent pour 0,4 ms de ce gain (19,46 → 19,05 ms à `scene` égale, 7,88 ms). Image :
1/255 d'écart au plus.

**Essayé sans le garder** : niveaux du bloom en R11G11B10F (dans le bruit) ; couleur de scène en R11G11B10F (−1,3 %, mais 20 % des pixels
changent de plus d'un niveau, 13/255 au plus) ; pré-passe sans effacement des couleurs (−0,015 ms).

**Budget proposé** : tout ce qui suit la scène, réflexions exceptées, ≤ 1 ms à cette taille (2,2 ms avant).

### Réflexions écran (2026-12-22, G1350 à G1354)

Scène `lighting`, tous les effets, release, 1430 × 1683, Vulkan, sans fenêtre : 10e centile de 300 images, médiane de trois tours entrelacés.
Le GPU était bridé en puissance (650 à 900 MHz environ) : la part de la passe `scene` du même lancement se compare d'une série à l'autre, les
millisecondes non. « Après » comprend `dev` du même jour.

| Passe | Avant | Après | Avec les rayons guides (4 pixels, option) |
| --- | ---: | ---: | ---: |
| `post.ssr.hiz`, part de `scene` | 0,047 | 0,028 | 0,028 |
| `post.ssr.guide` | — | — | 0,029 |
| `post.ssr.trace` | 0,342 | 0,191 | 0,136 |
| `post.ssr.copy`, puis `post.ssr.composite` | 0,034 | 0,012 | 0,013 |
| Réflexions, part de `scene` | **0,422** | **0,230** (0,230 à 0,246) | 0,206 |
| Réflexions | 3,69 ms | 1,91 ms | 1,71 ms |
| Somme des passes | 21,3 ms | 18,7 ms | 18,5 ms |

Cinq autres séries, GPU plus bridé encore, donnent 0,41 à 0,44 avant et 0,22 à 0,25 après. En fenêtre (gamescope, `--vsync off`, quatre paires
de lancements, machine chargée) : 23,0 à 27,2 ms par image avant, 20,9 à 24,3 après, soit 37 à 44 puis 41 à 48 images par seconde.
OpenGL (médianes de 300 images, deux tours) : 0,35 à 0,38 de la passe `scene` avant, 0,24 à 0,25 après ; tout le gain vient de la marche et
du report, la pyramide y coûte autant qu'avant (0,06).

Image par défaut : 65 pixels sur 2,4 millions au-delà d'un niveau, 9 au-delà de 8, 16/255 au plus. Avec les guides : 13 pixels de plus
d'un niveau d'écart avec elle, 18/255 au plus.

### Profondeur de champ, exposition automatique, flou de mouvement (2026-12-23, G1440 à G1447)

Une pièce, neuf blocs, soleil et bloom ; Vulkan, release, 1430 × 1683, sans fenêtre, 10e centile GPU, médiane de trois tours en ordre inversé. La
machine compilait en même temps : chaque temps est divisé par celui de `post.bloom.down0` (passe non touchée) du même lancement, puis multiplié
par sa valeur machine calme (0,174 ms). Profondeur de champ : mise au point à 16 m, f/1.4, 85 mm.

| Effet | Passes de l'effet, avant | Après | Total des passes, avant | Après |
| --- | ---: | ---: | ---: | ---: |
| Profondeur de champ, presque toute l'image floue | 1,62 ms | **0,81** | 2,72 ms | 1,90 |
| La même, 1000 petits cubes de couleurs (peu de zones unies) | 1,61 | **1,04** | 2,80 | 2,21 |
| La même, tout au point (f/22) | 0,91 | **0,32** | 2,02 | 1,44 |
| Exposition automatique | 1,35 | **0,07** | 2,34 | 1,05 |
| Flou de mouvement, caméra immobile | 0,33 | **0,14** | 1,63 | 1,45 |
| Flou de mouvement, caméra qui tourne | 1,76 | **1,08** | 2,87 | 2,21 |
| Étalonnage et vignettage, après le tonemapping (copie finale comprise) | 0,39 | **0,06** | 1,38 | 1,05 |
| Les cinq ensemble, caméra immobile, avec le bloom | | | 5,15 | **2,42** |

Image : 1/255 d'écart au plus, aucun pixel au-delà, dans toutes ces configurations. Exposition obtenue : la même à 0,01 % près dans une scène
sombre, une scène claire et le passage de l'une à l'autre ; −0,15 % sur une image faite exprès (rayures au pas de lecture, damier d'un pixel).

**À retenir** :
- Le flou de la profondeur de champ est limité par ses lectures : sin et cos remplacés par une rotation, rien ; deux fois moins
  d'échantillons, −47 %. Le gain vient des lectures évitées (tuile nette ou unie), sans toucher au nombre d'échantillons.
- Réduire l'image en tuiles : une petite cible où chaque pixel fait 64 lectures à la suite n'occupe pas le GPU. En deux passes (une ligne,
  puis huit), la même réduction passe de 0,086 à 0,057 ms ; en sens inverse, réunir les deux passes du flou de mouvement les a fait
  passer de 0,10 à 0,21 ms.

**Essayé sans le garder** :

| Essai | Résultat |
| --- | --- |
| Bloom : dernier agrandissement filtré d'avance à demi-résolution, une lecture par pixel au tonemapping (G1445) | `post.tonemap` −0,056 ms, passe de plus +0,072 |
| Profondeur de champ : couleurs « unies » à 1/64 près au lieu de 1/128 | `post.dof.gather` 0,287 → 0,285 ms : rien |
| Flou de mouvement : TileMax en une passe, quatre pixels par lecture | 0,10 → 0,21 ms |

**Budget proposé** à cette taille : profondeur de champ ≤ 1,1 ms, exposition automatique ≤ 0,1 ms, flou de mouvement ≤ 0,2 ms caméra immobile
et ≤ 1,2 ms caméra qui bouge.

### Cibles de la scène, verre et marche des réflexions (2026-12-22, G1381, G1410 à G1417)

Scène `lighting`, tous les effets, release, 1430 × 1683, sans fenêtre, 10e centile GPU de 300 images, cinq tours (OpenGL : trois) dont l'ordre
s'inverse, machine calme. « Après / avant » : médiane des rapports du même tour, corrigés de la fréquence du GPU par cinq passes que le lot ne
touche pas (`shadow.half`, `gi.half`, `post.bloom.down0` et `down1`, `gi.reflection.capture`) ; entre parenthèses, le plus petit et le plus
grand. « Avant » comprend les six branches de performance du même jour.

| Passe | Vulkan, avant | Après / avant | OpenGL, avant | Après / avant | Ce qui change |
| --- | ---: | ---: | ---: | ---: | --- |
| `depth-prepass` | 0,337 ms | **0,80** (0,77 à 0,80) | 0,452 ms | **0,76** | trois cibles au lieu de cinq, une seule effacée |
| `scene` | 2,682 ms | 1,00 (0,93 à 1,01) | 3,518 ms | **0,93** (0,91 à 0,95) | 16 octets écrits par pixel au lieu de 22 |
| `transmission` | 0,418 ms | **0,36** (0,34 à 0,36) | 0,462 ms | **0,36** | verre : ni demi-résolution, ni ombre, sonde ou lampe qui ne se voient pas |
| `post.ssr.hiz` | 0,186 ms | 1,09 (1,05 à 1,32) | 0,632 ms | 1,11 (1,00 à 1,13) | la rugosité est lue dans une cible RGBA8 au lieu de RG8 |
| `post.ssr.trace` | 1,043 ms | **0,92** (0,88 à 0,93) | 1,207 ms | **0,92** | marche en deux boucles |
| **Total des passes** | 6,94 ms | **0,941** (0,916 à 0,945) | 8,44 ms | **0,920** (0,917 à 0,925) | −0,4 et −0,7 ms |

Image : 1/255 d'écart au plus, aucun pixel au-delà.

**À retenir** : sous Vulkan, la passe `scene` est limitée par le calcul de l'éclairage, pas par ce qu'elle écrit. Lui retirer deux cibles ne
change pas son temps ; le gain des cibles est dans la pré-passe (0,07 ms), et la pyramide des réflexions en reprend 0,02.

Où part le temps de `post.ssr.trace` (par élimination) : marche 74 %, points touchés 16 % (dont le reflet des sondes, 2 %, et le cône de neuf
lectures, 4 %), préparation des rayons 10 %. Réunir le reflet des sondes du matériau et celui des réflexions rapporterait 0,02 ms : à laisser.

Où partait le temps du verre (`transmission`, essais de shader par élimination, part de la passe) : ombres 33 %, lampes de surface 32 %,
sondes 18 %, reste de la boucle des lumières 9 % ; scène réfractée, reflet des sondes et écriture, moins de 10 %.

**Essayé sans le garder** :

| Essai | Résultat |
| --- | --- |
| La scène garde les normales de la pré-passe au lieu de les réécrire (G1412) | `scene` 1,007 (0,977 à 1,029) : rien |
| Bloom réduit en neuf lectures au lieu de treize (G1414) | `post.bloom.down0` 0,62, `down1` 0,70 : environ −1 % du total, mais 2 365 pixels changent de plus d'un niveau, 148 de plus de 8, 56 au plus |
| Repère de demi-résolution calculé sans matrice (`half.guide`) | 1,04 (1,01 à 1,09) : rien |
| Marche des réflexions sans le choix perspective ou orthographique ; profondeur du texel sans branche | `post.ssr.trace` 1,01 et 1,02 : rien |

**Budget proposé** : `transmission` ≤ 0,2 ms pour un verre de 53 000 pixels à cette taille.

### Travail du processeur (2026-12-22, G1370 à G1374)

Scène `lighting`, tous les effets. Le temps du processeur dépend de la charge et du cœur où tombe le fil ; les comptes ci-dessous n'en
dépendent pas : fil principal, sans fenêtre, 640 × 400, pilote logiciel lavapipe (Mesa), 35 images après les 20 premières (18 en debug),
instructions du mode utilisateur (compteur du processeur, pilote compris). Image identique à l'octet.

| Par image | Release avant | Release après | Debug avant | Debug après |
| --- | ---: | ---: | ---: | ---: |
| Instructions | 25,1 millions | **1,7 million** | 74,4 millions | **16,4 millions** |
| Allocations | 67 370 | **751** | 97 330 | **12 530** (couche de validation comprise) |
| Appels Vulkan | 6 598 | **1 820** | 6 599 | **1 811** |

En OpenGL (llvmpipe, 40 images moins 20) : 61,7 → 31,1 millions d'instructions, 47 500 → 1 710 allocations par image.

En fenêtre (gamescope sans affichage, 1430 × 1683, Vulkan, `--vsync off`, `--perf-report`), deux tours entrelacés, machine chargée par
d'autres compilations : debug 27 et 42 → **49 et 52 images/s** (travail du processeur 29,0 et 20,7 → 12,8 et 11,2 ms) ; release 55 et 53 →
56 et 54 images/s (12,6 et 10,3 → **2,4 et 2,8 ms**) : le GPU y fixe la cadence. À titre indicatif : la mesure sur une machine au repos
manque encore.

En debug, le moteur seul coûte 2,0 millions d'instructions par image ; le reste est la validation Vulkan, qui se paie à l'appel. Les
options de compilation du debug (`-O1 -g`) n'y changent donc presque rien.

### Lumières de surface et objets lumineux (2026-12-22, G1361 à G1364)

Scène `lighting`, tous les effets, release, 1430 × 1683, pleine résolution, 10e centile de 300 images, médiane de trois tours entrelacés.
« Avant » : `e3faee37`. La machine servait à d'autres travaux pendant ces séries et la fréquence du GPU changeait d'un tour à l'autre : les
temps sont donc rapportés à une passe témoin du même lancement, que le changement ne touche pas (`post.bloom.composite`).

| Temps rapporté au témoin | Avant | Après | Écart |
| --- | ---: | ---: | ---: |
| Vulkan, total des passes | 49,5 | 39,2 | **−21 %** |
| Vulkan, passe `scene` | 20,5 | 11,1 | −46 % |
| OpenGL, total des passes | 55,2 | 45,1 | **−18 %** |
| Vulkan, total, une lumière de surface ombrée (boucle commune, G1364) | 49,9 | 43,8 | −12 % |

En millisecondes, série calme de la nuit du 2026-12-22 (même calcul, avant la fusion de `dev`) : passe `scene` 5,89 → 3,17 ms, passe
`transmission` 0,64 → 0,49 ms, total 15,26 → 12,44 ms. Le même programme sans aucune lumière de surface : `scene` 1,74 ms. Le néon, le disque
et le cube coûtaient donc 4,1 ms dans cette passe, et en coûtent 1,4.

Étapes, passe `scene` rapportée au reste de l'image (chaque ligne : sa propre série ; la première, bruitée : meilleur de deux tours) :

| Étape | Avant | Après |
| --- | ---: | ---: |
| Calcul de loin au second ordre au lieu des sept points, pavé et boucle à part compris (G1361 à G1364) | 0,60 | 0,40 |
| Vue, matrice du lobe et décalage de la caméra calculés une fois par pixel | 0,40 | 0,36 |
| Tout, mais dans la boucle commune | 0,70 | 0,50 |

Image : 12 pixels de plus de 1/255 sur 2 406 690 (Vulkan ; 13 sous OpenGL), 34/255 au plus, au bord de la boule de verre. Avant ce
changement, Vulkan et OpenGL différaient déjà de plus de 1/255 sur 16 pixels, au même endroit.

Essayé sans gain : une seule copie de l'intégrale pour le diffus et le spéculaire, et une seule boucle pour les polygones coupés et
entiers. Le programme est plus court (5 920 instructions au lieu de 6 389), mais pas plus rapide : dans la boucle commune, il perd tout le
gain du pavé réuni.

### Lampes, ombres et shader de scène ensemble (2026-12-22, G1380, G1400)

Scène `lighting`, tous les effets, release, 1430 × 1683, Vulkan, 10e centile de 300 images, médiane de trois tours entrelacés, machine peu
chargée. « Base » : les six zones de la première série assemblées. Témoin : `post.bloom.down0` du même lancement (la fréquence du GPU change).

| | Base | Lumières de surface à demi-résolution (`--half-area-lights on`) |
| --- | ---: | ---: |
| Passe `scene` | 3,3 à 3,5 ms | **1,8 ms** |
| Passe `area.half` | | 0,49 ms |
| Total des passes | 8,3 à 8,6 ms | **7,0 ms** |
| Total rapporté au témoin | 42,5 à 42,8 | 38,5 (−9 à −10 %) |
| En fenêtre, `--vsync off`, série 1 (deux tours) | 104 à 105 images/s | **126 à 130 images/s** |
| En fenêtre, série 2, plus tard (trois tours) | 126 à 128 images/s | **163 à 164 images/s** |

Les deux séries en fenêtre ont le même binaire : seule la fréquence laissée au GPU a changé entre elles, on ne compare que dans une série. Le
temps baisse plus que le rapport au témoin : le GPU, bridé en puissance, monte en fréquence quand il a moins à faire. Image : 10 pixels sur
2 406 690 à plus de 1/255, 2/255 au plus, au pied du cube qui luit (OpenGL : les mêmes chiffres). OpenGL, deux tours : passe `scene` 3,7 → 2,2 ms,
total rapporté au témoin 43,1 → 40,4 (−6 %).

Avec les bords rapides (`--half-exact-edges off`), deux tours : total rapporté au témoin 40,5 → 35,8 (−12 %). Le calcul entier des lampes reste
aux bords : sans lui, encore 2,5 % de moins, mais une ligne visible au pied du cube (104/255).

Une lumière de surface **ombrée** (`--area-shadows on` : le disque projette l'ombre du tabouret) :

| Total rapporté au témoin (passe `scene`, ms) | Avant G1400 | Après G1400 | Et les deux autres à demi-résolution |
| --- | ---: | ---: | ---: |
| Première série | 45,2 (3,9) | 44,6 (3,6) | 41,7 (2,4) |
| Seconde série | 44,3 (3,7) | 44,5 (3,6) | |

G1400 seul ne gagne donc presque rien : depuis la lecture des ombres en une boucle (G1316), garder les lampes dans la boucle commune ne coûte plus
que 0,1 à 0,3 ms. Il sert à G1380, qui sans lui n'aurait pu servir dans une scène dont une lampe est ombrée.

Ce qui reste dans la passe `scene` avec la demi-résolution (1,8 ms), par élimination, deux tours : boucle des autres lumières (soleil, lampe)
0,4 ms ; calcul entier aux bords 0,4 ms ; reflet des sondes par objet 0,05 ms ; le reste est la lecture des tuiles et l'écriture des cibles.

Essais non gardés : deux boucles à part, les lampes ombrées après les ombres (44,6 contre 44,4) ; ombres en pleine résolution calculées
d'avance (58,2 contre 57,9) ; repli de la tuile à 25 ou 12 % d'écart entre voisins au lieu de 6 (38,3 partout, plus de pixels changés) ;
passe `area.half` en deux temps, de loin puis de près (le compilateur reste en SIMD8).

### Effets d'image ensemble (2026-12-23, G1490 à G1496)

Même banc que ci-dessous, release, 1430 × 1683, Vulkan, 10e centile, médiane de deux ou trois tours en ordre alterné, machine partagée. Le GPU
tournait entre 100 et 750 MHz (2 250 au plus) : chaque lancement est ramené à la même durée de `depth-prepass` + `scene`. **Lire de gauche
à droite seulement** ; les temps absolus sont deux à quatre fois ceux d'une machine au calme, sauf la ligne marquée.

| | Avant | Après |
| --- | ---: | ---: |
| FSR 1 à 0,67 : passe `upscale`, machine au calme (G1494) | 0,99 ms | **0,49 ms** |
| — total de l'image | 1,52 ms | **1,02 ms** |
| — cour de la démo, `upscale` | 4,07 ms | 1,92 ms |
| — vallée de la démo, `upscale` | 4,02 ms | 2,96 ms |
| — pire cas forcé, aucun pixel uni, `upscale` | 0,99 ms | 1,09 ms |
| SMAA après le tonemapping, option `onOutput` (G1491) : ses passes ensemble | 0,96 ms | **0,74 ms** |
| — total de l'image (trois séries) | 1 | 0,89 à 0,92 |
| TAA en dernier (G1492) : sa passe + `upscale` | 1,90 ms | **1,65 ms** |
| — total de l'image | 1 | 0,92 |
| Option `stableClip` (G1495), TAA : `aa.taa.resolve` ; total | 1,67 ; 3,52 ms | 1,38 ; 3,22 ms |
| — vallée de la démo, `aa.taa.resolve` ; total | 1,06 ; 2,32 ms | 0,99 ; 2,24 ms |
| Option `stableClip` (G1495), TAAU à 0,67 : `upscale` ; total | 2,55 ; 3,52 ms | 1,97 ; 2,91 ms |
| — vallée de la démo, `upscale` ; total | 3,99 ; 5,65 ms | 3,56 ; 5,22 ms |

Processeur (G1490), instructions par image de tous les fils, shaders déjà en cache, sans dépendre de la fréquence : TAA seul 742 000 → 627 000
(−15 %) ; tous les effets et l'éclairage global 4,53 → 3,91 millions (−14 %). Avant, le TAA faisait refaire le graphe entier à chaque image.

Image, après le même nombre d'images : TAA et TAAU par défaut identiques à l'octet ; FSR 1, 1/255 au plus partout ; TAA en dernier, 1/255 au
plus ; SMAA identique par défaut ; avec `onOutput`, 72 pixels sur 2,4 millions au-delà d'un niveau, 15/255 au plus, tous sur un même contour dont le contraste est au seuil ; tous les
effets ensemble dans l'ordre conseillé, identique (TAA après le tonemapping : 1/255). Scène `lighting`, trois tours : total × 0,996.

**Option `stableClip`** (`--taa-stable-clip on`), 960 × 720, 40 images, écart quadratique à un rendu 4 × 4 fois plus fin :

| Vallée | Image entière | Pixels changés | Sur ces pixels |
| --- | ---: | ---: | ---: |
| TAA | 4,03 → 3,95 | 6 049 | 18,9 → 17,3 |
| TAAU à 0,67 | 5,11 → 4,93 | 20 532 | 14,3 → 12,4 |

**Essayé sans gain** :

| Essai | Résultat |
| --- | --- |
| Image tonemappée en RGBA8 au lieu de RGBA16F avant FSR 1 et TAAU | `upscale` 3,73 → 3,74 ms et 3,40 → 3,60 : ces passes sont limitées par les calculs |
| Tonemapping écrit en RGBA8, contours du SMAA lus en RGBA8 | 0,315 → 0,311 et 0,280 → 0,277 ms : le gain de G1491 vient des carrés, pas du format |
| Profondeur de champ composée hors de l'historique du TAA (G1493) | total +1,7 et +2,1 % |
| TAA : couleurs partagées par quatre pixels (`subgroupQuadSwap*`), ordre des sommes gardé | image identique, `aa.taa.resolve` 0,98 → 0,97 ms ; ordre libre : 0,87, mais 182 pixels changent |
| Raccourci des zones unies dans le TAA et le TAAU sans `stableClip` | 582 et 2 576 pixels changés dans la vallée, 47/255 au plus |
| RCAS arrêté dans une zone unie | `upscale` −0,02 ms |

### Anticrénelage et mise à l'échelle (2026-12-23, G1430 à G1436)

Banc de comparaison hors du dépôt (une pièce fixe, bloom et tonemapping), release, 1430 × 1683, Vulkan, 10e centile de 80 images, médiane de trois ou
quatre tours en ordre alterné. La machine était partagée et la fréquence du GPU changeait d'un lancement à l'autre : chaque lancement est
ramené à la même durée de deux passes témoins (`post.tonemap` + `post.bloom.down0`, 0,39 ms). À comparer entre colonnes seulement ; pour
les deux agrandissements, les témoins tournent sur une image plus petite, donc seul le rapport compte.

| | Avant | Après |
| --- | ---: | ---: |
| TAA : `aa.taa.resolve` | 1,29 ms | **1,05 ms** |
| TAA : `aa.taa.copy` | 0,19 ms | 0 |
| TAA : total de l'image, dont 0,14 ms gagnées par les lampes (G1420) | 2,75 ms | 2,17 ms |
| TAA avec `TaaSettings::sceneDepth` (option, G1436) : total | | 2,06 ms (contre 2,16 éteinte, même série) |
| TAAU à 0,67 : passe `upscale` | 1 | **0,61** |
| TAAU à 0,67 : total de l'image (temps bruts, GPU stable) | 2,84 ms | 1,98 ms |
| SMAA : ses passes ensemble | 0,59 ms | **0,46 ms** |
| SMAA : dont marquage des carrés, poids, mélange et retour | 0 ; 0,19 ; 0,23 ms | 0,05 ; 0,13 ; 0,10 ms |
| SMAA : total de l'image | 1,64 ms | 1,53 ms |
| FSR 1 à 0,67 : passe `upscale` | 1 | 0,97 |

Compilateur Intel (Mesa 26.1.6) : `taa_resolve.frag` 675 instructions et 34 lectures ou écritures → 619 et 24, en SIMD16 ; `taau_resolve.frag`
735 et 29 en SIMD8 → 737 et 26 en SIMD16 ; EASU 442 et 14 en SIMD8 → 443 et 13 en SIMD16.

Avec la démo (`--post hdr`, trois tours, temps ramenés à la même passe `scene`), où le dernier effet écrit maintenant la sortie lui-même : sans
anticrénelage 0,80 → 0,56 ms, FXAA 1,08 → 0,87 ms, SMAA 1,50 → 1,30 ms. SMAA par carrés dans la cour de la démo, pleine de contours : aucun gain.

Image, après le même nombre d'images. SMAA, FXAA et FSR 1 : identiques à l'octet, Vulkan et OpenGL. TAAU : 4 pixels sur 2,4 millions au-delà d'un
niveau, 8/255 au plus ; foule animée (691 000 pixels), 48 pixels, 13/255. TAA : identique à l'octet sur l'image de mesure ; foule animée,
1 pixel à 2/255 sous Vulkan, 1/255 au plus sous OpenGL.

**Option `TaaSettings::sceneDepth`** (`--taa-scene-depth on`, G1436) : environ 0,10 ms par image sur 2,16 (−4 %, six tours : 0,06 dans la passe du TAA, 0,03 dans la scène et sa pré-passe). Foule animée : 73 pixels sur 691 000 au-delà d'un niveau, 36 au-delà de 8, 103/255 au plus. Tout vient de la foule, qui n'écrit
pas les AOV et que le TAA voit alors à sa vraie profondeur : avec l'AOV, l'écart tombe à 1/255. Face à une image suréchantillonnée 4 × 4, l'erreur
quadratique des pixels changés baisse (28,1 → 23,7).

Essais non gardés : TAAU avec encore moins de calculs (622 instructions, passe × 0,55, soit 0,12 ms de moins), car l'historique est sensible aux
arrondis : 1 641 pixels des contours changeaient dans la foule animée, 45/255 au plus, sans être plus près de la référence (6,867 contre 6,865) ;
TAA à 561 instructions (facteurs du passage en YCoCg réunis, centre compté en premier) : environ 0,1 ms de moins, mais 436 pixels de contours changés dans
la foule animée, 18/255 au plus ; couleurs du TAA en demi-flottants (`float16_t` : 602 instructions au lieu de 561, non mesuré en temps) ; marquage du SMAA par
carrés de 32 pixels, 289 lectures chacun (0,15 ms : trop peu de fils, qui attendent leurs lectures ; 0,09 ms avec 25 lectures par carré de 8, 0,05
avec 16).

### Boucle des lumières (2026-12-23, G1420 à G1423)

Banc de la comparaison par effet (une pièce, neuf blocs, soleil, bloom, pré-passe), release, 1430 × 1683, Vulkan, 10e centile, médiane de deux ou trois
tours entrelacés. La machine compilait pendant les séries et la fréquence du GPU variait d'un facteur cinq : les temps sont rapportés à un
témoin du même lancement (`post.bloom.down0` et `down1`) et ramenés à sa valeur sur la machine au repos (0,227 ms). « Avant » : `5fa0ff3a`.

| Total calibré par image (passe `scene`), ms | Avant | Après | Écart du total |
| --- | ---: | ---: | ---: |
| 1 lumière ponctuelle | 1,16 (0,49) | 0,88 (0,25) | −24 % |
| 10 lumières ponctuelles | 2,81 (2,11) | 1,26 (0,62) | −55 % |
| 100 lumières ponctuelles | 17,5 (16,6) | 5,1 (4,4) | **−71 %** |
| 100 lumières ponctuelles, forward+ | 6,75 (5,80) | 3,16 (2,33) | −53 % |
| 1 lampe de surface, demi-résolution permise | 1,91 (0,78) | 1,25 (0,55) | −34 % |
| 10 lampes de surface | 2,27 (0,82) | 2,15 (0,82) | −5 % |
| 100 lampes de surface | 6,55 (1,35) | 5,18 (1,18) | −21 % |
| 100 lampes de surface, forward+ | 11,7 (10,8) | 5,6 (2,4) | **−52 %** |
| Vallée de la démo, passe `scene` seule | 1,15 | 0,85 | −26 % |
| Foule de 1000 de la démo, passe `scene` seule | 0,84 | 0,62 | −26 % |

La vallée et la foule avaient reculé avec les optimisations du 2026-12-22 : 0,83 et 0,62 avant elles (`e3faee37`). Elles sont revenues à ce temps.

**Pourquoi** : le compilateur d'Intel refusait le SIMD16 à `mesh.frag` dès que le calcul des lumières de surface était dans le programme, même
sans aucune lampe dans la scène. Sans lui : 1 554 → 305 instructions, huit boucles → une, SIMD8 → SIMD16. Pour 100
lumières ponctuelles, la passe `scene` rapportée au témoin passe ainsi de 81 à 47 ; la nouvelle boucle (portée d'abord, Phong sans `pow`)
fait le reste, jusqu'à 23.
Relire la borne de la boucle à chaque tour, soupçonné d'abord, ne change rien : le compilateur la sortait déjà.

Seuils de la tuile des lampes de surface (G1422), total calibré en ms, lampes de 1,2 × 0,3 m :

| Lampes | Tuile | Chaque pixel | | Lampes | Tuile | Chaque pixel |
| --- | ---: | ---: | --- | --- | ---: | ---: |
| 4, seules | 1,98 | **1,59** | | 2, avec ombres à demi-résolution | 2,44 | **2,31** |
| 6, seules | 2,01 | **1,75** | | 3, avec ombres | 2,42 | 2,43 |
| 8, seules | 2,12 | **2,04** | | 4, avec ombres | 2,60 | 2,56 |
| 10, seules | 2,12 | 2,11 | | 2, avec éclairage global à demi-résolution | 2,65 | **2,48** |
| 8, forward+ | 2,24 | **1,91** | | 3, avec éclairage global | 2,70 | **2,62** |
| 14, forward+ | 2,39 | **2,26** | | 4, avec éclairage global | **2,71** | 2,77 |
| 24, forward+ | **2,85** | 3,14 | | 50, forward+ | **3,58** | 4,47 |

Retenu : 10 seules, 3 avec une autre demi-résolution, le double en forward+. À trois lampes les deux se valent dans ce banc, mais la scène
`lighting` (néon, disque et cube, plus chers) y gagne encore : total rapporté au témoin 39,9 à chaque pixel, 35,3 avec la tuile.

Forward ou forward+, lumières ponctuelles de 6 m de portée, total calibré en ms (pré-passe comprise des deux côtés) :

| Lumières | 4 | 8 | 16 | 32 | 100 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Forward | 0,97 | 1,16 | 1,53 | 2,17 | 4,5 |
| Forward+ | 0,93 | 1,02 | 1,23 | 1,52 | 3,1 |

### Beaucoup de lumières avec d'autres effets (2026-12-23, G1470 à G1473)

Même banc, demi-résolutions permises (éclairage global, ombres, lampes). Pour chaque version, le plus rapide de deux lancements entrelacés ou plus,
rapporté au témoin du même lancement (`post.bloom.down0` et `down1`, 0,227 ms au repos). « Avant » : `aa064858`. Un écart de moins de
0,1 ms est du bruit : la machine compilait, et la fréquence du GPU variait.

| Total calibré par image (passe `scene`), ms | Avant | Après | Écart du total |
| --- | ---: | ---: | ---: |
| 100 ponctuelles, éclairage global, ombres | 11,8 (10,1) | 4,3 (1,5) | **−64 %** |
| Les mêmes en forward+ | 8,0 (5,9) | 4,1 (1,6) | **−49 %** |
| 100 objets lumineux, 100 cubes, éclairage global, ombres | 8,2 (6,1) | 5,5 (2,7) | −33 % |
| 100 objets lumineux, 100 miroirs, éclairage global | 9,5 (6,9) | 7,1 (3,5) | −25 % |
| 100 lampes de surface, 100 miroirs | 10,0 (4,9) | 7,3 (1,2) | −27 % |
| 100 lampes de surface, 100 objets lumineux | 10,9 (6,7) | 7,8 (0,9) | −28 % |
| 100 verres, 100 ponctuelles | 8,3 (4,4) | 5,2 (0,6) | −38 % |
| 100 verres, 100 objets lumineux | 4,7 (2,3) | 4,1 (0,9) | −13 % |
| 100 ponctuelles seules | 4,6 (3,8) | 2,4 (0,6) | −47 % |
| 100 ponctuelles, éclairage global, ombres, demi-résolutions **refusées** (défaut du moteur) | 11,0 (9,9) | 11,2 (10,0) | bruit |
| 100 modèles PBR, 100 ponctuelles | 6,5 (5,6) | 4,5 (2,6) | −31 % |
| 10 ponctuelles seules | 1,30 (0,61) | 1,20 (0,54) | bruit |
| 1000 personnages et ombres douces | 4,04 (1,85) | 4,06 (1,86) | 0 |
| 100 verres seuls | 1,30 (0,23) | 1,28 (0,23) | 0 |
| 100 lampes de surface seules, neuf blocs | 5,15 (1,18) | 5,39 (0,92) | **+4 %** |
| Éclairage global seul | 2,12 (0,90) | 2,12 (0,92) | 0 |
| Ombres douces seules | 1,99 (0,82) | 2,02 (0,82) | bruit |
| Image complète (tous les effets, nombres courants) | 7,9 (2,0) | 7,9 (2,0) | 0 |
| Scène `lighting`, total rapporté au témoin (deux séries) | 34,0 ; 34,8 | 34,3 ; 32,9 | bruit |

100 objets lumineux dépassent le budget de 32 lumières (G930) : le moteur les remplace par 32 ponctuelles, d'où le gain de G1470.

**Pourquoi c'était si cher** : seul, `mesh.frag` tient en SIMD16 (309 instructions). Avec l'éclairage global (1 042), les ombres (1 204) ou les deux
(1 812), le compilateur d'Intel ne trouve plus assez de registres et n'accepte que le SIMD8 : chaque lumière de la boucle coûte le
double. Sortir la boucle des lumières du reste ne suffit pas à retrouver le SIMD16 : les sondes et les ombres seules l'en empêchent déjà. Il fallait la
sortir du programme : c'est la tuile.

**Bords** : ce que coûte le calcul entier des lampes aux bords, mesuré en le retirant : 3,5 ms sur 100 lampes et 100 miroirs. Les pixels
auxiliaires en faisaient 2,6 (mesuré avec la passe des bords : les deux ne s'additionnent pas). Une fois écartés, calculer les bords à part (« area.edges ») gagne encore 2,1 ms avec 100 lampes et 100 miroirs, et
coûte plus qu'il ne rapporte avec 10 lampes ou moins (+0,24), ou avec 100 lampes et presque aucun objet (+0,24) : d'où le seuil de 32 lampes, qui ne voit pas le nombre d'objets.
En forward+, un pixel de bord ne calcule que les lumières de son cluster : 100 lampes seules 5,69 → 6,32 ms avec la passe, 100 lampes et 100 miroirs 10,2 → 9,3 (GPU plus
ou moins ralenti, environ −0,5 à fréquence égale). Elle y est donc éteinte par défaut (`HalfAreaMinimum::edgesClustered`).

**Seuils de la tuile** pour les ponctuelles (portée 6 m), total calibré en ms :

| Ponctuelles | 24, seules | 40, seules | 64, seules | 5, avec ombres | 6, avec ombres |
| --- | ---: | ---: | ---: | ---: | ---: |
| Tuile | 1,75 | **1,84** | **2,09** | | 2,27 |
| Chaque pixel | **1,66** | 2,07 | 2,88 | 2,24 | |

Retenu : 32 seules, 6 avec une autre demi-résolution (une lumière de plus, au passage du seuil, ne change alors pas le temps), le double en forward+.

Essayé sans gain : boucle des ponctuelles à part, dans un programme qui a aussi l'éclairage global ou les ombres (+300 instructions, 0,1 à 0,2 ms de
plus par image, même avec une seule lumière) ; boucle intérieure des groupes de quatre déroulée par le compilateur (ombres seules +18 %) ; « area.edges » pour
des ponctuelles seules (0,44 ms de recherche des bords pour 0,13 gagnées sans objet, égalité avec 100 cubes) ; premier rejet du verre avec la direction du reflet
gardée en registre (le programme perdait le SIMD16 : passe `transmission` 3,2 → 4,5 ms).

### Beaucoup d'objets avec les ombres et l'éclairage global (2026-12-23, G1480 à G1485)

Même banc et même calibrage que ci-dessous, 1430 × 1683, Vulkan, release. « Avant » : `aa064858` (copies de modèles et
boucle des lumières comprises). Image identique à l'octet dans toutes ces lignes. « Ombres » : soleil, ombres douces ; « GI » : 300 sondes et
une lampe qui bouge, donc des captures à chaque image.

| GPU par image, ms | Avant | Après | Passe qui change |
| --- | ---: | ---: | --- |
| 1000 personnages, ombres et GI (*) | 20,7 à 22,5 | **6,5 à 6,9** | `gi.capture` 15,3 → 0,43 ; `shadow.atlas` 0,81 → 0,35 |
| 100 personnages, ombres et GI | 6,2 | **5,0** | `gi.capture` 1,32 → 0,27 |
| 1000 cubes séparés, ombres et GI | 5,8 | 5,4 | `gi.capture` 0,51 → 0,22 |
| 1000 personnages, ombres | 5,5 | 5,2 | `shadow.atlas` 0,71 → 0,42 |
| 1000 personnages dont la plupart hors champ (*) | 1,31 | **0,69** | `depth-prepass` 0,33 → 0,03 ; `scene` 0,31 → 0,02 |
| 1000 personnages, ni ombres ni GI | 1,81 | 1,80 | aucune |
| Image complète, tous les effets, peu d'objets (*) | 9,60 | 9,72 | aucune : dans le bruit |

Témoin : la somme des passes que le lot ne touche pas (bloom, tonemapping, `half.guide`, `shadow.half`, `gi.project`), trois tours. (*) Témoin
`post.bloom.down0` seul, deux tours. Scène `lighting` : image identique, total rapporté au témoin 34,2 → 34,6, dans le bruit. « gi.half » lit
0,03 à 0,06 ms de plus quand `gi.capture` raccourcit, sans que son travail ait changé ; cause non cherchée, comprise dans les totaux.

Processeur : fil principal, le plus petit des tours, sur une machine partagée (à comparer de gauche à droite) ; instructions et appels avec le
pilote logiciel, qui ne dépendent pas de la charge.

| Par image | Avant, ms | Après, ms | Instructions | Appels Vulkan |
| --- | ---: | ---: | ---: | ---: |
| 1000 personnages, ombres et GI | 110,5 | **8,7** | 494 → 37 M | 504 948 → 10 746 |
| 1000 personnages, ombres | 14,8 | **6,6** | 50 → 25 M | 24 142 → 8 222 |
| 100 personnages, ombres et GI | 14,9 | **3,1** | 50 → 6,5 M | 51 933 → 3 223 |
| 1000 cubes séparés, ombres et GI | 7,3 | **3,2** | 41 → 13 M | 19 743 → 4 503 |
| 1000 personnages, ni ombres ni GI | 4,7 | 4,1 | 17 à 19 M des deux côtés | 4 712 → 4 710 |
| Tout × 100 (***) | 32,0 | **15,3** | 36 → 27 M | 9 555 → 5 039 |
| Tout × 1000, image de 357 × 420 (**) | 66 | **21** | 254 → 124 M | 74 267 → 24 244 |

(***) GPU inchangé (61,2 et 61,7) : ce sont les lampes. Instructions et appels avec 10 lampes de surface au lieu de 100.
(**) Mesuré juste avant les dernières économies par objet ; instructions et appels avec 10 lampes de surface au lieu de 1000.

Foule de 1000 membres dans la pré-passe (`CrowdRenderer::setDepthPrepass`, G1484, éteinte par défaut), un ou deux tours :

| GPU par image, ms | Hors de la pré-passe | Dans la pré-passe |
| --- | ---: | ---: |
| 100 membres, ombres de contact | 4,75 | **4,05** |
| 1000 membres, ombres de contact | 5,71 | 5,53 |
| 1000 membres, ombres sans contact | **3,81** | 4,21 |
| 1000 membres, TAA | **3,11** | 3,51 |
| 1000 membres seuls | **1,49** | 1,82 |

### Copies de modèles, dessins regroupés, plans à relief (2026-12-23, G1460 à G1467)

Banc de la comparaison par effet (une pièce, soleil, bloom, pré-passe), release, 1430 × 1683, Vulkan, deux ou trois tours entrelacés. GPU :
somme des passes, 10e centile, rapportée à un témoin du même lancement (`post.bloom.down0`) et ramenée à sa valeur au repos (0,227 ms), car
la machine compilait et la fréquence du GPU variait. Processeur : fil principal, le plus petit des tours. « Avant » : `5fa0ff3a`. « Après »
contient aussi la boucle des lumières ci-dessus (G1420, G1421).

| 1430 × 1683, Vulkan, release | GPU avant, ms | GPU après, ms | Processeur avant, ms | Processeur après, ms |
| --- | ---: | ---: | ---: | ---: |
| 1000 personnages animés (*) | 4,4 | **1,8** | 22,6 | **3,0** |
| 1000 modèles PBR | 4,0 | **1,8** | 11,2 | **1,0** |
| 1000 formes dessinées seules | 1,40 | 1,21 | 3,5 | **1,1** |
| 1000 transparents | 1,65 | 1,48 | 1,7 | 1,6 |
| 100 personnages animés | 1,64 | 1,31 | 2,1 | **0,6** |
| 64 plans à relief | 13,4 | **5,3** | 0,8 | 0,5 |
| 16 plans à relief | 4,5 | **2,7** | 0,3 | 0,3 |
| 4 plans à relief | 2,3 | 1,8 | 0,5 | 0,4 |
| 1 plan à relief | 1,66 | 1,33 | 0,3 | 0,3 |
| Foule de 1000 de la démo (**) | 2,14 | 2,04 | 1,11 | 0,82 |

(*) « Avant » : le code du lot où seul le chargement est corrigé (G1460), sinon une minute et demie de chargement par lancement. Un tour,
20 images. (**) GPU non calibré, médiane.

Part de chaque lot sur le GPU, mesurée avec le code d'avant la fusion des deux branches : 1000 modèles 4,0 → 1,99 par ce lot, puis 1,78 ;
16 plans 4,5 → 2,77, puis 2,5 ; 100 personnages 1,64 → 1,51, puis 1,30. Pour les formes seules et les transparents, **tout le gain
du GPU vient de la boucle des lumières** ; ce lot n'y réduit que le travail du processeur.

Travail du fil principal, pilote logiciel (il ne dépend pas de la charge de la machine) :

| Par image | Instructions avant | Instructions après | Appels Vulkan avant | Appels Vulkan après |
| --- | ---: | ---: | ---: | ---: |
| 1000 modèles PBR | 35,0 M | 5,0 M | 24 079 | 105 |
| 1000 formes dessinées seules | 16,4 M | 4,6 M | 8 081 | 2 133 |
| 1000 personnages animés (*) | 64,1 M | 33,6 M | 36 079 | 4 779 |
| 1000 transparents | 9,1 M | 4,1 M | 4 100 | 4 100 |
| Foule de 1000 de la démo | 18,1 M | 4,7 M | 144 | 145 |

Chargement : une copie de plus d'un personnage coûtait 80 à 90 ms (lancement entier avec 100 copies : 12,7 s, contre 4,5 s avec une seule).
Mille copies ajoutent maintenant environ 0,06 s aux 0,9 s de compilation du premier (profil du chargement, pilote logiciel).

Essayé sans gain : retirer aux modèles le calcul des lampes de surface (G1420 pour les programmes imposés) : 1,89 ms dans les deux cas à 1000
modèles, 1,09 contre 1,10 à dix.

## Coût des effets (2026-12-23)

Tableaux : page du site « Coût des effets » (`site/src/content/docs/guides/rendu-3d/cout-des-effets.mdx`). « Avant » : `e3faee37` (`dev` après
#192, avec la demi-résolution des ombres et de l'éclairage global). « Après » : `dev` avec les réglages choisis par l'auteur (#211, A165).

- **Banc** écrit pour cette comparaison, hors du dépôt : une pièce fixe, neuf blocs, un soleil, un bloom, puis N exemplaires d'un effet (1, 10, 100 et 1000, ou
  quatre nombres jusqu'à la limite du moteur). 225 configurations, Vulkan, release, sans fenêtre, 1430 × 1683.
- **Temps retenu** : 10e centile du temps de GPU des images d'un lancement, puis le plus petit des lancements. Le coût d'un effet est l'écart avec la pièce seule.
- **Témoin** : la passe `post.bloom.down0`, 0,167 ms au repos. Au-dessus, le GPU est ralenti et la mesure est refaite. Sans objet au-delà de 12 ms par image.
- **Limites du moteur** : 4 ponctuelles à ombre, 8 projecteurs ou lampes de surface à ombre, 8 sondes de réflexion, 32 lumières pour les objets
  lumineux, 12 ombres dédiées dans l'atlas par défaut. Les plans à relief n'en ont pas : le banc s'arrête à 64.
- **Non mesuré** : temps sous OpenGL et Metal, une autre carte graphique, les niveaux de détail, les effets écrits par un jeu.

## Gains du lot

Une seule correction, sûre et petite, retenue (image identique à l'octet, 30 captures) : **plus de barrière OpenGL entre des
dessins qui ne font que lire le stockage** (G962, G1206). Avant, une barrière précédait chaque dessin d'une passe qui lit un
tampon de stockage dès le deuxième ; les captures de sondes (des centaines de petits dessins) en étaient sérialisées.

| Mesure (1920 × 1080, OpenGL) | Avant (`1050232c`) | Après (`6d5f15cf`) | Vulkan (inchangé) |
| --- | ---: | ---: | ---: |
| `lighting`, image médiane (`--perf-report`) | 50,03 ms | **30,52 ms** | 29,00 → 28,93 ms |
| `lighting`, `gi.capture` | 16,24 ms | **0,67 ms** | 0,43 ms |
| `lighting`, `gi.reflection.capture` | 3,66 ms | **0,53 ms** | 0,51 ms |
| `lighting`, coût de l'éclairage global (`lighting_costs.py`) | 25,03 ms | **5,99 ms** | 3,81 → 4,16 ms |
| `lighting`, total des passes, tout allumé (`lighting_costs.py`) | 49,58 ms | **30,56 ms** | 28,31 → 28,68 ms |
| Cour, passe de scène (`default --ui off`) | 0,32 ms | 0,27 ms | 0,35 ms |
| `valley`, passe de scène | 1,57 ms | 1,45 ms | 1,52 ms |
| `anim`, passe de scène | 0,99 ms | 0,88 ms | 0,89 ms |

Même commande et même méthode que plus haut ; série « avant » de 17 h 54 à 18 h 23, « après » de 18 h 43 à 19 h 11, charge 3,5 à
6,7 dans les deux.
Cas de test : « GI GPU cost » sous OpenGL, captures 5,51 → **0,20 ms** ; « GI M10-L6b GPU cost », phase de mise à jour
10,1 → **1,53 ms** par image (Vulkan : 0,22 et 1,77 ms).

## Cas de coût des tests, au repos

Chaque cas lancé seul, une fois, binaire release des tests (`apps/demo/bin/tests/tests "-tc=<cas>" -s`). Série « au repos »
le 2026-12-12 de 18 h 25 à 18 h 28 (binaire `1050232c`, avant la correction des barrières), charge 4,8 à 5,8 ; série « après »
de 19 h 11 à 19 h 12 (binaire `6d5f15cf`), charge 3,7 à 5,2. Colonne de droite : chiffres des lots d'origine, mesurés pendant
que d'autres lots occupaient la machine (sections de `docs/STATUS.md`).

| Cas (taille) | Au repos : OpenGL | Au repos : Vulkan | Après la correction (OpenGL) | Sous charge (lot d'origine) |
| --- | --- | --- | --- | --- |
| « REN-40 GPU cost » (640 × 360, 16 plans ; trié / OIT 1 passe / 2 passes) | 0,44 / 0,55 / 0,79 ms | 0,37 / 0,51 / 0,68 ms | 0,35 / 0,44 / 0,62 ms | OpenGL 0,45 / 0,56 / 0,79, Vulkan 0,37 / 0,52 / 0,69 ms (L5) |
| « REN-20a GPU cost » (960 × 540 ; profondeur de champ / flou de mouvement) | 0,94 / 0,45 ms | 0,99 / 0,46 ms | — | OpenGL 1,3 à 1,5 / 0,42 à 0,54, Vulkan 1,1 à 2,7 / 0,57 à 0,59 ms (L2) |
| « REN-20b FSR1 GPU cost » (vers 1080p, EASU + RCAS, échelles 0,5 à 0,77) | 1,55 à 1,56 ms | 1,60 à 1,74 ms | — | OpenGL 5,4 à 7,7, Vulkan 6,2 à 9,2 ms (L4b) |
| « TAAU GPU cost » (vers 1080p, échelles 0,5 / 0,67 / 0,77) | 3,32 / 3,39 / 3,27 ms | 2,37 / 2,70 / 2,94 ms | — | OpenGL 3,65 / 2,92 / 2,72, Vulkan 3,25 / 4,01 / 3,76 ms (L13) |
| « REN-19 SMAA cost » (1080 × 1080, avant / après L6) | 1,14 / 1,37 ms | 1,20 / 1,43 ms | — | après L6 : OpenGL 1,9 à 3,5, Vulkan 2,5 à 5,0 ms (L6) |
| « M10bis-L8 indicative GPU cost » (1024² ; sans / les trois couches) | 0,61 / 1,29 ms | 0,69 / 1,49 ms | 0,61 / 1,29 ms | OpenGL 0,53 / 1,00, Vulkan 0,66 / 2,81 ms (L8) |
| « M10bis-L9 indicative GPU cost » (1024² ; opaque / verre) | 0,58 / 1,02 ms | 0,63 / 1,36 ms | 0,56 / 1,02 ms | OpenGL 0,58 à 0,60 / 1,01 à 1,02, Vulkan 0,64 à 0,65 / 1,38 à 1,39 ms (L9) |
| « M10bis-L10 GPU cost » (10 000 instances, 256² ; culling CPU, sans / avec AOV) | 0,37 / 0,56 ms | 0,37 / 0,58 ms | — | OpenGL 0,9 à 2,3 / 1,2 à 3,5, Vulkan 1,3 à 3,6 / 1,2 à 4,3 ms (L10) |
| « M10bis-L11 GPU cost » (1280 × 720 ; scène, ombres de contact 12 / 24 pas) | 1,43 ms, +1,06 / +1,89 ms | 1,39 à 1,54 ms, +1,11 / +1,99 ms | 1,43 ms, +1,06 / +1,89 ms | scène 4,9 à 10,5 ms, +3 à +11 / +6 à +17 ms (L11) |
| « PCSS GPU cost » (1280 × 720 ; PCF / PCSS haut) | 2,71 / 3,78 ms | 2,75 / 3,79 à 4,45 ms | 2,72 / 3,78 ms | OpenGL 7,2 à 7,6 / 12,3 à 13,0, Vulkan 7,5 à 7,9 / 13,0 à 17,0 ms (M10 L4) |
| « Dedicated shadows GPU cost » (1280 × 720 ; atlas avec / sans ombres dédiées) | 0,97 / 0,61 ms | 1,06 / 0,54 ms | 0,97 / 0,61 ms | OpenGL 2,3 à 7,5 / 1,0 à 2,8, Vulkan 3,9 à 7,8 / 1,3 à 3,1 ms (M10 L8) |
| « SSR GPU cost » (1280 × 720 ; marche linéaire / Hi-Z) | 2,08 / 1,48 ms | 2,13 / 1,46 ms | 2,08 / 1,48 ms | OpenGL 2,03 / 1,50, Vulkan 2,13 / 1,46 ms (M10 L3) |
| « GI GPU cost » (8 sondes × 6 × 16², captures) | 5,51 ms | 0,22 ms | **0,20 ms** | OpenGL 4,1 à 5,6, Vulkan 0,21 ms (M10 L6) |
| « GI M10-L6b GPU cost » (phase de mise à jour, par image) | 10,1 ms | 1,77 ms | **1,53 ms** | OpenGL 13 à 20, Vulkan 8,6 à 9,8 ms (M10 L6b) |
| « EXT-03 ray-traced sun shadows » (16 142 triangles, ombres + AO × 16) | — | logiciel 1,94 à 2,01, matériel 16,0 à 16,2 ms | — | logiciel 2,0 à 3,2, matériel 17 à 17,4 ms (L7) |

Au repos, les coûts de L4b, L10, L11, M10 L4 et M10 L8 sont deux à cinq fois plus bas que sous charge ; les autres changent
peu. La correction des barrières divise par 27 les captures de sondes sous OpenGL et par 6,6 la phase de mise à jour de
l'éclairage global ; elle enlève aussi 0,1 à 0,2 ms à l'OIT (16 dessins qui lisent les lumières) ; les autres cas sont
inchangés (aucune barrière en trop dans leurs passes).

## API-27 (changement de scène préparé), au repos

`apps/demo/bin/tests/tests "-tc=API-27 a heavy scene*"`, cinq fois de suite (binaire release des tests, 2026-12-12, 18 h 23 à
18 h 25, charge 3,7 à 5,7, avant la correction des barrières, qui ne touche pas ces programmes de façon mesurable) :

| Passage | OpenGL : préparé | OpenGL : sans préparation | Vulkan : préparé | Vulkan : sans préparation |
| --- | ---: | ---: | ---: | ---: |
| 1 | 361 ms | 2 356 ms | 245 ms | 1 984 ms |
| 2 | 423 ms | 1 254 ms | 223 ms | 769 ms |
| 3 | 394 ms | 892 ms | 226 ms | 749 ms |
| 4 | 374 ms | 906 ms | 237 ms | 762 ms |
| 5 | 497 ms (cas en échec : > 453 ms) | 907 ms | 235 ms | 860 ms |

Le chiffre d'environ 1 000 ms sous OpenGL d'un lot précédent venait de la charge de la machine ; celui de 177 à 300 ms de G1155
ne vaut plus au repos : 361 à 497 ms sous OpenGL, 223 à 245 ms sous Vulkan (G1208).

## Coût des compteurs

Les compteurs de mémoire (un ajout atomique par création et par libération) et de commandes (une addition par dessin) ne
coûtent rien de mesurable. Binaire de base (`ef54593a`, avant le lot) et binaire du lot, **sans** `--perf-report`, entrelacés :
`--headless --size 1920x1080 --capture-frames 1000`, ligne `Perf: frameMedianMs` de la démo.

| Scène | API | Base : image médiane (ms) | Lot : image médiane (ms) |
| --- | --- | ---: | ---: |
| `default --ui off --shadows on` | OpenGL | 2,21 (2,01 à 2,25) | 2,14 (2,06 à 2,15) |
| | Vulkan | 1,51 (1,31 à 1,53) | 1,40 (1,29 à 1,55) |
| `mixed --ui off` | OpenGL | 0,79 (0,79 à 0,80) | 0,80 (0,79 à 0,82) |
| | Vulkan | 0,434 (0,432 à 0,443) | 0,434 (0,433 à 0,449) |

Six passages par case, 2026-12-12, 17 h 49 à 17 h 54, charge 4,4 à 7,7.
Les écarts restent dans le bruit d'un passage à l'autre (le binaire de base varie de 0,2 ms sur la cour). Le temps de travail
CPU médian (`workMedianMs`) est bimodal sur les deux binaires (0,12 ou 0,30 ms selon le cœur où tombe le fil principal :
la machine n'a que quelques cœurs en ligne, de fréquences différentes) : il ne sert pas à comparer. Un second passage épinglé
sur un cœur (`taskset`) n'a pas pu tourner : à 19 h 14, seuls les cœurs 0, 20 et 21 étaient en ligne (G1204).

## Rapports de la CI (M10 bis L21)

Le workflow `.github/workflows/perf.yml` (A157 point 9, décision de l'auteur du 2026-12-12 ; choix de mise en place : A160)
écrit les rapports `--perf-report` des scènes de la démo **à chaque push sur `dev` et sur `main`** et sur lancement manuel
(*Actions › Performance reports › Run workflow*), jamais sur une pull request ; un push qui ne change que `site/` ou des
fichiers Markdown ne le lance pas.

- **Où les trouver** : onglet *Actions* du dépôt, workflow « Performance reports », un run par push ; en bas de la page du
  run, artefact **`perf-reports-linux-x64-mesa`** (gardé 90 jours, ou la limite du dépôt si elle est plus courte) : un
  `<configuration>-<api>.json` par scène et par API, la sortie de la démo (`.log`) et `summary.md`. Le même résumé
  (tableaux de `tools/perf_report.py --passes --top 5`, pilotes, modèle du processeur) est affiché sur la page du run
  (*Summary*). En ligne de commande : `gh run list --workflow perf.yml --branch dev`, puis
  `gh run download <id> -n perf-reports-linux-x64-mesa`.
- **Ce qui est mesuré** : binaire release (`make all-release`), `tools/ci-perf-reports.sh` : six configurations (`default`
  avec `--ui off` et `--ui hud`, `mixed`, `valley`, `anim`, `lighting`), OpenGL (llvmpipe) et Vulkan (lavapipe) de Mesa
  25.2.8, comme les tests GPU de la CI, `--headless --size 1280x720 --strict-backend`, 120 images par rapport (24 pour
  `lighting`, qui en fait une à deux par seconde sous llvmpipe), le premier quart non mesuré.
- **Pas de seuil** : le job n'échoue que si la démo échoue (code de sortie non nul ou rapport absent), jamais sur un temps.
- **Lecture** : le rendu se fait sur le processeur du runner, dont le modèle change d'un run à l'autre (ligne « CPU » du
  résumé) ; ces chiffres se comparent **entre runs de ce workflow, à processeur égal**, jamais avec les tableaux ci-dessus
  (autre GPU). Ce qui ne dépend pas du processeur se compare directement : dessins, passes, mémoire comptée par le RHI. Deux
  runs se comparent en mettant côte à côte `python3 tools/perf_report.py A/*.json` et `python3 tools/perf_report.py B/*.json`
  (donnés ensemble, les rapports d'une même configuration et d'un même pilote sont réunis en une médiane), ou par `diff` des
  JSON (clés dans un ordre fixe).
- **En local**, même commande que la CI (Mesa 25.2.8 ou le pilote de la machine) :

  ```bash
  make all-release
  sh tools/ci-perf-reports.sh build/perf-reports        # PERF_SCENES, PERF_APIS, PERF_SIZE, PERF_FRAMES : voir l'en-tête du script
  ```

  Binaire : `apps/demo/bin/release/Orosmo` s'il existe, sinon `apps/demo/bin/release/{{PROJECT_NAME}}` (nom dans un clone
  propre, G1213) ; un second argument donne un autre chemin.
- **Mesure locale du lot** (2026-12-12, Mesa 25.2.8, `LP_NUM_THREADS=4`, Intel Core Ultra 7 155H chargé par d'autres
  compilations) : les douze rapports en 3 min 13 s (5 à 20 s par configuration de la cour, de `valley` et d'`anim`, 51 et 54 s
  pour `lighting`) ; sur le runner, plus lent, compter 6 à 10 minutes, plus la construction (G1231).
