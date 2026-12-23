---
title: Options de la démo
description: Toutes les options de ligne de commande de apps/demo, avec leur valeur par défaut, leurs bornes et les combinaisons refusées.
sidebar:
  order: 1
---

La démo est le binaire `apps/demo/bin/debug/main` (ou `apps/demo/bin/release/Orosmo`, `make all-release`), construit par `make all-debug` ; la même démo se [télécharge toute prête](/demarrer/demo/#télécharger-la-démo). Syntaxe : `--option valeur`
ou `--option=valeur` ; `-h` équivaut à `--help`. Une option inconnue arrête la démo avec `Unknown argument: …` et rappelle
l'usage. Pour passer des options, lancez le binaire (voir [Explorer la démo](/demarrer/demo/)). Source :
[`apps/demo/src/launch_options.cpp`](https://github.com/TimotheSandt/Orosmo/blob/dev/apps/demo/src/launch_options.cpp).

Les valeurs de `--api`, `--ui`, `--hud`, `--theme`, `--tab`, `--post`, `--aa`, `--lighting`, `--shadow-quality`, `--gpu-timings`, `--graph-cache`, `--vsync` et
`--direct-present` ignorent la casse. Celles de `--shadows`, `--gpu-driven`, `--scene`, `--debug-view` et `--transparent-shadow` doivent
être écrites en minuscules.

## Backend

| Option | Valeurs | Défaut | Effet |
|---|---|---|---|
| `--api`, `--backend` | `vulkan` (`vk`), `opengl` (`gl`), `metal` | `vulkan` | API graphique. Si Vulkan ne démarre pas, la raison est écrite et OpenGL est utilisé. `metal` est refusé (Absent). |
| `--strict-backend` | (aucune) | repli permis | Interdit le repli sur OpenGL : sortie en erreur si Vulkan ne démarre pas. |
| `--choose-api` | (aucune) | non | Menu interactif au démarrage (Entrée choisit Vulkan). |
| `--list-apis` | (aucune) | non | Écrit l'état des trois API et quitte. |
| `--help`, `-h` | (aucune) | non | Écrit l'usage et quitte. |

## Cadence

| Option | Valeurs | Défaut | Effet |
|---|---|---|---|
| `--vsync` | `on`, `off`, ou sans valeur (= `on`) | `on` | Synchronisation verticale. `off` : pas de limite. Sans effet avec `--headless`. |
| `--fps-limit` | `0`, ou 10 à 1000 | `0` (aucune) | Limite à N images par seconde et coupe la vsync. |
| `--direct-present` | `on`, `off` | `on` | Vulkan dessine directement dans l'image de la fenêtre. `off` revient à la copie. Sans effet sur OpenGL et avec `--headless`. |
| `--gpu-timings` | `auto`, `on`, `off` | `auto` | Minuteries GPU. `auto` : seulement quand le panneau de performances affiche des temps GPU (`--hud full` ou `graph`). |
| `--frames-in-flight` | 1 à 3 | `2` | Nombre d'images que le processeur prépare d'avance sur le GPU. |
| `--graph-cache` | `on`, `off` | `on` | Garde le graphe de passes d'une image à l'autre tant que plugins, signatures de leurs passes, cibles, tailles et modes de rendu ne changent pas (un plugin sans signature, comme les post-traitements, le GPU-driven et les vues, le fait reconstruire à chaque image) ; `off` le reconstruit à chaque image. |

## Capture et mode sans fenêtre

| Option | Valeurs | Défaut | Effet |
|---|---|---|---|
| `--headless` | (aucune) | non | Aucune fenêtre : périphérique hors écran, pas de temps fixe (1/60 s), aucune entrée. Rend `--capture-frames` images puis quitte. |
| `--capture` | dossier | aucun | Après `--capture-frames` images, écrit `scene.png` et `ui.png` dans le dossier, puis quitte. Un chemin relatif part du dossier de lancement. |
| `--capture-frames` | 1 à 100000 | `10` | Nombre d'images rendues avant la capture ou la sortie. |
| `--hover` | identifiant | aucun | Place le pointeur simulé sur l'élément d'interface portant cet `id` pendant la capture. |
| `--click` | identifiant | aucun | Clique sur cet élément pendant la capture. |
| `--focus` | identifiant | aucun | Donne le focus clavier à cet élément ; l'anneau de focus est dessiné (au moins 2 images). |
| `--size` | `WxH` | `1280x720` | Taille de la vue. Minimum 640x400, maximum 16384 par côté. |

## Rapport de performance (M10 bis L15)

| Option | Valeurs | Défaut | Effet |
|---|---|---|---|
| `--perf-report` | fichier | aucun | Rend `--perf-frames` images, puis écrit un rapport JSON et quitte : temps CPU et GPU de chaque passe (médiane, 95e centile), temps d'image, draw calls, dispatches, mémoire par catégorie, résolution, API, GPU, pilote et réglages. Allume les minuteries GPU, sauf `--gpu-timings off` explicite. Un chemin relatif part du dossier de lancement ; un dossier absent arrête la démo avant la première image. Avec une fenêtre, utiliser `--vsync off` pour mesurer plus que la cadence de l'écran. |
| `--perf-frames` | 8 à 100000 | `600` | Images rendues pour le rapport ; le premier quart (préchauffage) n'est pas mesuré. Demande `--perf-report`. |

Le format du fichier et sa lecture : [Rapport de performance](/guides/noyau/rapport-de-performance/).

## Interface

| Option | Valeurs | Défaut | Effet |
|---|---|---|---|
| `--ui` | `off`, `hud`, `full` | `hud` | Aucune interface, panneau de performances seul, ou interface complète. |
| `--hud` | `off`, `fps`, `full`, `graph` | `full` | Niveau du panneau de performances. `Ctrl+F` passe au suivant : off, fps, full, graph. |
| `--theme` | `dark`, `light`, `framed`, `argile` | `dark` | Thème de l'interface. |
| `--tab` | `scene`, `widgets`, `controls`, `color`, `windows`, `layout`, `themes` | `scene` | Onglet ouvert de l'interface complète. |

## Rendu

| Option | Valeurs | Défaut | Effet |
|---|---|---|---|
| `--shadows` | `on`, `off` | `off` | Ombres en cascade avec cache. |
| `--shadow-quality` | `low`, `medium`, `high` | `high` | Préréglage des ombres (résolution et nombre des cascades, taille de l'atlas, résolution des projecteurs, rayon du PCF, portée, cadence de mise à jour). `high` est égal aux réglages du moteur (`ShadowSettings{}`). Demande `--shadows on`. |
| `--soft-shadows` | `on`, `off` | `off` (cour), `on` (`--scene lighting`) | Pénombre variable (PCSS, M10) : le bord de l'ombre s'élargit avec la distance entre l'objet et l'ombre. Demande `--shadows on` dans la cour. |
| `--contact-shadows` | `on`, `off` | `off` | Ombres de contact du soleil (courte marche en espace écran vers la lumière, M10 bis L11) ; active la profondeur de la scène en texture. Scène par défaut seulement (pas `valley`). Demande `--shadows on`. |
| `--cascade-blend` | `0` à `0.5` | `0` | Fondu entre cascades : fraction du demi-côté de la tuile où une cascade se mélange à la suivante (M10 bis L11). Demande `--shadows on`. |
| `--transparent-shadow` | `none`, `full`, `masked`, `dithered` | absent | Ombre des vitres de `--scene mixed`. Demande `--shadows on`. Absent : les vitres ne projettent pas d'ombre. |
| `--post` | `none`, `hdr`, `bloom`, `full` | `none` | `hdr` : scène HDR et tonemapping ACES. `bloom` : + bloom. `full` : + exposition automatique, étalonnage par LUT, vignettage. |
| `--aa` | `none`, `fxaa`, `smaa`, `taa` | `none` | Anticrénelage. |
| `--taa-scene-depth` | `on`, `off` | `off` | Avec `--aa taa` : le TAA lit la profondeur de la scène au lieu d'une sortie à part (G1436). Un peu moins cher ; change les pixels d'une foule. |
| `--taa-stable-clip` | `on`, `off` | `off` | Avec `--aa taa` ou `--upscale taau` : l'arrondi de l'image gardée ne trouble plus la comparaison avec l'image en cours (G1495). Bords mieux lissés, un peu moins cher sur les surfaces unies ; des pixels de bord changent. |
| `--smaa-on-output` | `on`, `off` | `off` | Avec `--aa smaa` : le SMAA corrige sur place l'image déjà affichable, seulement là où il y a un contour (G1491). Moins cher ; un contour dont le contraste tombe juste au seuil peut basculer. |
| `--upscale` | `bilinear`, `fsr1`, `taau` | `bilinear` | Agrandissement de la scène rendue plus petite (`--render-scale`) : bilinéaire, AMD FSR1 ou TAAU (remplace `--aa`, anticrénèle aussi à l'échelle 1). |
| `--render-scale` | `0.25` à `1` | `1` (menu) | Échelle de rendu de la scène au démarrage, comme le menu de la scène. |
| `--dynamic-resolution` | ms, au-delà de 0 et jusqu'à 1000 | absent | Résolution dynamique (REN-20) : l'échelle de rendu suit le temps GPU d'une image pour tenir ce budget (de 0,5 à 1 ; sans minuteries GPU, le temps CPU de l'image) ; elle pilote alors l'échelle du menu. Dans `--scene lighting` : agrandie par FSR 1, allumée d'office en fenêtre (budget de 15 ms sans l'option), la touche 8 l'éteint ou la rallume ; jamais d'office pour `--headless`, `--capture`, `--perf-report` ni `--gpu-timings on`. |
| `--dof` | `D,N[,F]` | absent | Profondeur de champ (REN-20) : nette à D mètres (au-delà de 0), floue devant et derrière, plus avec une petite ouverture N (f-stop, 0,7 à 32) et une longue focale F (mm, 1 à 1000 ; absente : celle du champ de vision). Exemple : `--dof 6,2.8` ou `--dof 6,1.4,85`. |
| `--motion-blur` | `0` à `1` | absent | Flou de mouvement (REN-20) : ce qui bouge à l'écran est flouté le long de son mouvement ; la valeur est la part de l'image où l'obturateur reste ouvert (0,5 : 180°). |
| `--lighting` | `forward`, `forwardplus` (ou `forward+`) | `forward` | `forwardplus` : éclairage clusterisé ; retombe sur forward sans compute. |
| `--lights` | 0 à 100000 | `0` | Nombre de lumières ponctuelles déterministes, en plus du soleil. |

## Scène

| Option | Valeurs | Défaut | Effet |
|---|---|---|---|
| `--scene` | `default`, `mixed`, `anim`, `valley`, `valley-dusk`, `lighting` | `default` | `mixed` : transparents triés et 2D dans le monde. `anim` : personnage glTF animé et foule de 1000 agents ; sa texture est rechargée à chaud. `valley` : paysage low poly généré par le code (graine 7) à la place de la cour, soleil bas, longues ombres avec `--shadows on` ; `valley-dusk` : la même vallée au crépuscule, fenêtres et lanternes allumées (bloom avec `--post bloom` ou `full`). Avec ces deux scènes, `--instances` et `--lights` sont ignorées. |
| `--scene lighting` | | | La scène de l'éclairage avancé de M10, à la place de la cour (voir [Éclairage avancé](/guides/rendu-3d/eclairage-avance/) et ci-dessous). |
| `--instances` | 0 à 1000000 | `0` | N objets instanciés autour de la cour (culling, LOD, un draw call par lot). |
| `--gpu-driven` | `on`, `off` | `off` | Culling des `--instances` sur le GPU (multi-draw indirect, occlusion Hi-Z). Retombe sur le CPU sans compute. |

## Éclairage avancé (`--scene lighting`, M10)

Une boîte ouverte en haut et devant (murs rouge et vert, sol brillant), éclairée par un néon et un disque lumineux, une lampe
ponctuelle ombrée, un soleil large et un cube qui luit ; un tabouret, un poteau et une sphère y projettent leurs ombres. La scène
est jouée par l'[API simple](/reference/api-simple/) : chaque effet est **allumé par défaut** et s'éteint seul par son option.
Avec une fenêtre, la caméra est libre, comme dans la cour : `Z Q S D`, `Espace`, `Maj gauche` pour se déplacer, `A` / `E` pour la
vitesse, clic droit maintenu pour regarder (curseur capturé), `R` pour revenir à la vue de départ. Sans fenêtre (`--headless`,
`--capture`, `--bake-lighting`), aucune entrée n'est lue : la caméra reste à la vue de départ, et les objets ne changent pas —
deux captures, avec et sans un effet, se comparent pixel à pixel.

En fenêtre, le panneau de performances (*performance HUD*) est affiché, comme dans la cour : `--hud off|fps|full|graph` choisit
le niveau de départ (`full` par défaut), `Ctrl+F` passe au suivant, `--ui off` le retire. Il donne les FPS (moyenne, 1 % bas,
min, max), le temps de mise à jour et de dessin de l'image (attente de la vsync et du GPU comprise), le temps GPU de chaque
passe (les plus chères d'abord) et leur somme, ce qui borne l'image (GPU, vsync ou CPU, estimé), le build (`debug` : validation
graphique demandée), les appels de dessin, les lumières, l'état de l'éclairage global, les effets allumés, le périphérique, la
résolution et la mémoire. Les minuteries GPU suivent `--gpu-timings` : en `auto`, elles ne tournent qu'aux niveaux `full` et
`graph`. Le panneau n'est jamais dessiné dans une capture, une cuisson ou un `--perf-report` (images et mesures inchangées).
Le temps de dessin comprend l'attente de la vsync et du GPU : l'API simple ne les sépare pas (G1305).

| Option | Valeurs | Défaut | Effet éteint |
|---|---|---|---|
| `--point-shadows` | `on`, `off` | `on` | La lampe ponctuelle ne projette plus d'ombre (M10 L1). |
| `--area-lights` | `on`, `off` | `on` | Le néon et le disque (lumières de surface, L2) sont remplacés par une ponctuelle chacun, au même endroit. |
| `--ssr` | `on`, `off` | `on` | Pas de réflexions écran (L3) : le plugin n'est pas créé, ses passes disparaissent du graphe. |
| `--soft-shadows` | `on`, `off` | `on` | Bord d'ombre fixe au lieu de la pénombre variable (L4). |
| `--emissive-lighting` | `on`, `off` | `on` | Le cube luit sans éclairer ses voisins (L5). |
| `--gi` | `on`, `off` | `on` | Pas d'éclairage global par sondes (L6) : plugin non créé, la lumière ne rebondit pas. |
| `--baked-lighting` | `on`, `off` | `off` | `on` : l'éclairage précalculé (sondes et lightmaps, L7) est lu dans `bin/<build>/baked/m10-lighting.oglight` au lieu des captures en temps réel ; les lumières passent en `Mixed`. |
| `--dedicated-shadows` | `on`, `off` | `on` | Les pièces du tabouret ont l'ombre ordinaire au lieu de leur image dédiée (L8). |
| `--gi-volumes` | `on`, `off` | `off` | `on` : un second volume de sondes, plus fin (0,3 m), sur le cube lumineux et la sphère ; il l'emporte dans sa boîte, avec un fondu d'une demi-cellule (M10 bis L12). |
| `--gi-cascades` | `on`, `off` | `off` | `on` : des sondes qui suivent la caméra (`probeCascades`, M10 bis L12). |
| `--half-gi` | `on`, `off` | `on` | Éclairage global à demi-résolution (G1312) ; `off` : calculé pour chaque pixel. |
| `--half-shadows` | `on`, `off` | `on` | Ombres à demi-résolution (G1314) ; `off` : calculées pour chaque pixel. |
| `--half-area-lights` | `on`, `off` | `on` | Lumières sans ombre (néon, disque, cube qui luit, ponctuelles) à demi-résolution (G1380, G1470) ; `off` : calculées pour chaque pixel. |
| `--half-exact-edges` | `on`, `off` | `on` | Bords de la demi-résolution calculés en entier (G1315) ; `off` : bords rapides. |
| `--area-shadows` | `on`, `off` | `off` | `on` : le disque au-dessus du tabouret projette une ombre (G1400) ; sert à mesurer une lumière de surface ombrée. |
| `--glass` | `on`, `off` | `on` | La boule de verre (transparence par transmission) et son socle ; `off` : absents, pour mesurer ce que coûte la transparence. |
| `--bake-lighting` | (aucune) | non | Cuit l'éclairage précalculé de la scène dans `bin/<build>/baked/m10-lighting.oglight`, puis quitte. |
| `--lightmapper` | `cpu`, `gpu`, `auto` | non | M10 bis L14, avec `--scene lighting` et `--bake-lighting` : calcul des lightmaps sur le processeur (défaut : même fichier sur toutes les plateformes) ou le GPU (proche du résultat du processeur sans en donner les mêmes octets ; mêmes octets d'une cuisson à l'autre sur une même machine ; repli sur le processeur sans *compute*) ; `auto` prend le GPU s'il le peut. Le journal dit lequel a servi (`Lightmaps baked: … lightmapper gpu, … ms`). Sans `--scene lighting` ou sans `--bake-lighting` : refusé. |

La scène lit aussi `--api`, `--strict-backend`, `--headless`, `--size`, `--vsync`, `--capture`, `--capture-frames` (capture :
`scene.png` seule) et `--shadow-quality`. Elle refuse `--fps-limit` (au-dessus de 0) : l'API simple qui la joue n'a pas de
limite de cadence, seulement `--vsync on` ou `off` (G1125). Avec `--gpu-timings on`, elle écrit à la fin le **temps GPU de chaque passe** du
graphe sur la seconde moitié des images, médiane et 10e centile (`Perf: pass timers source=gpu`, puis `Perf: pass <nom> gpuMedianMs=… gpuLowMs=…` ;
sans horodatages, temps CPU : `source=cpu` et clés `cpuMedianMs`, `cpuLowMs`), et l'état de l'éclairage global
(`Perf: gi updating=…` : les sondes travaillent-elles encore) ; `tools/lighting_costs.py` les rassemble en
tableaux (tout allumé, puis un effet éteint à la fois). En fenêtre, les touches **1 à 7** allument ou éteignent les effets dans
l'ordre du tableau (sans l'éclairage précalculé), la touche **8** la résolution dynamique (*dynamic resolution* : plus d'images par
seconde, image un peu plus douce), **Échap** quitte. À `--capture-frames 120`, l'éclairage global est déjà
visible, mais les sondes sont encore en cours de convergence (huit mises à jour par image : environ 430 images pour cette
scène ; `Perf: gi updating=0`, avec `--gpu-timings on`, indique qu'elles ont fini).

## Debug

| Option | Valeurs | Défaut | Effet |
|---|---|---|---|
| `--debug-tools` | (aucune) | non | Ouvre les [outils de debug](/guides/interface/outils-debug/) au démarrage (F12 les ouvre et ferme). |
| `--debug-tab` | `console`, `widgets`, `entities`, `profiler` | `widgets` | Onglet des outils de debug ; ouvre les outils. |
| `--debug-view` | `none`, `normals`, `albedo`, `overdraw`, `lod`, `wireframe`, `motion`, `uv2`, `cascades`, `clusters` | `none` | Mode d'affichage de debug. `lod` n'a d'effet qu'avec `--instances` ; `uv2` montre les UV2 des lightmaps (gris violet sans UV2) ; `cascades` teinte chaque pixel par la cascade d'ombre qui l'ombre (sans effet sans `--shadows on`) ; `clusters` montre les lumières par cluster en carte de chaleur (sans effet sans `--lighting forwardplus`). |
| `--freeze-frustum` | (aucune) | non | Fige le frustum de culling des objets instanciés à la première image et le dessine (demande `--instances`). |

## Simulation

| Option | Valeurs | Défaut | Effet |
|---|---|---|---|
| `--sim-agents` | 1 à 1000000 | aucun | Fait tourner N agents sur la [simulation à pas fixe](/guides/scene/simulation/), sans fenêtre ni périphérique graphique, écrit l'empreinte de l'état et quitte. |
| `--seed` | entier non signé de 64 bits | `42` | Graine de la simulation. Demande `--sim-agents`. |
| `--sim-steps` | 0 à 10000000 | `1000` | Nombre de pas joués. Demande `--sim-agents`. |

Même graine et même nombre de pas : même empreinte à chaque lancement (`tests/demo/agent_simulation_tests.cpp` la compare
à une valeur figée).

## Combinaisons refusées

| Combinaison | Message | Raison |
|---|---|---|
| `--click` avec `--capture-frames` < 3 | `--click requires --capture-frames 3 or more` | le clic a besoin de quelques images |
| `--hover` avec `--capture-frames` < 2 | `--hover requires --capture-frames 2 or more` | idem |
| `--focus` avec `--capture-frames` < 2 | `--focus requires --capture-frames 2 or more` | idem |
| `--seed` ou `--sim-steps` sans `--sim-agents` | `--seed and --sim-steps require --sim-agents` | |
| `--sim-agents` avec `--headless` ou `--capture` | `--sim-agents runs without window nor graphics device: it cannot be combined with --headless or --capture` | la simulation n'ouvre aucun périphérique |
| `--point-shadows`, `--area-lights`, `--ssr`, `--emissive-lighting`, `--gi`, `--baked-lighting`, `--dedicated-shadows`, `--gi-volumes`, `--gi-cascades`, `--half-gi`, `--half-shadows`, `--half-area-lights`, `--half-exact-edges`, `--area-shadows`, `--glass`, `--lightmapper` ou `--bake-lighting` sans `--scene lighting` | `--ssr requires --scene lighting` (nom de l'option) | options de cette scène seulement |
| `--scene lighting` avec `--instances`, `--gpu-driven`, `--lights`, `--post`, `--aa`, `--debug-view`, `--transparent-shadow`, `--freeze-frustum`, `--lighting forwardplus`, `--shadows off`, `--contact-shadows on`, `--cascade-blend` non nul, `--upscale` autre que `bilinear`, `--render-scale`, `--dof`, `--motion-blur`, `--fps-limit` (au-dessus de 0), `--hover`, `--click` ou `--focus` | `--post is not read by --scene lighting` (nom de l'option) | options de la cour, que la scène ne lit pas (`--fps-limit` : l'API simple n'a pas de limite de cadence) |
| `--lightmapper` sans `--bake-lighting` | `--lightmapper chooses the lightmap baker: it requires --bake-lighting` | rien à cuire |
| `--lightmapper` d'une autre valeur | `Invalid value for --lightmapper (expected cpu, gpu or auto)` | |
| `--bake-lighting` avec `--capture` | `--bake-lighting bakes then quits: it cannot be combined with --capture` | la cuisson ne rend pas d'image |
| `--bake-lighting` avec `--baked-lighting on` | `--bake-lighting writes the baked file that --baked-lighting on reads: run them in two commands` | on ne lit pas le fichier qu'on est en train d'écrire |
| `--fps-limit` > 0 avec `--vsync on` explicite | `--fps-limit turns the vertical synchronization off: it cannot be combined with --vsync on` | deux cadences contradictoires |
| `--api metal` | refus avec message du backend | Metal n'existe pas encore |
| `--size` sous 640x400 | `Invalid value for --size (expected WxH, at least 640x400): …` | taille minimale |
| `--perf-frames` sans `--perf-report` | `--perf-frames requires --perf-report` | le nombre d'images n'a de sens que pour le rapport |
| `--perf-report` avec `--capture` | `--perf-report renders --perf-frames frames then quits: it cannot be combined with --capture` | deux nombres d'images contradictoires |
| `--perf-report` avec `--bake-lighting` | `--perf-report measures frames: it cannot be combined with --bake-lighting` | la cuisson ne rend pas d'image |
| `--perf-report` avec `--sim-agents` | `--perf-report measures the rendering: it cannot be combined with --sim-agents` | la simulation ne rend rien |
| `--perf-frames` hors bornes | `Invalid frame count for --perf-frames (8 to 100000): …` | |
| `--gpu-driven`, `--shadows` autre que `on` ou `off` | `Invalid value for --gpu-driven (expected on or off)` | |

Les messages sont ceux du code, en anglais.

## Exemples

```bash
apps/demo/bin/debug/main --api opengl --headless --capture /tmp/out
apps/demo/bin/debug/main --scene mixed --shadows on --transparent-shadow dithered
apps/demo/bin/debug/main --shadows on --shadow-quality low
apps/demo/bin/debug/main --scene lighting                                     # touches 1 à 7 : effets, 8 : résolution dynamique, ZQSD et clic droit : caméra, R : vue de départ, Ctrl+F : panneau, Échap : quitter
apps/demo/bin/release/Orosmo --scene lighting --vsync off                       # FPS réels : release (debug demande la validation graphique), sans vsync
apps/demo/bin/debug/main --scene lighting --headless --capture /tmp/avec --capture-frames 120
apps/demo/bin/debug/main --scene lighting --headless --capture /tmp/sans-gi --capture-frames 120 --gi off
apps/demo/bin/release/Orosmo --scene lighting --headless --gpu-timings on --capture-frames 240   # make all-release
apps/demo/bin/debug/main --scene lighting --headless --bake-lighting && apps/demo/bin/debug/main --scene lighting --baked-lighting on --gi off
apps/demo/bin/debug/main --shadows on --contact-shadows on --cascade-blend 0.1
apps/demo/bin/debug/main --sim-agents 500 --seed 42 --sim-steps 1000
apps/demo/bin/release/Orosmo --headless --size 1920x1080 --shadows on --perf-report /tmp/perf.json   # rapport JSON, 600 images
python3 tools/perf_report.py /tmp/perf.json                                                         # le même en tableaux Markdown
apps/demo/bin/debug/main --debug-tools --debug-tab entities
apps/demo/bin/debug/main --instances 10000 --gpu-driven on --hud graph
apps/demo/bin/debug/main --ui full --theme light --tab widgets --headless --click fruit --capture /tmp/dropdown --capture-frames 5
```
