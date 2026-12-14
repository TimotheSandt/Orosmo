---
title: "Rapport de performance et mémoire du GPU"
description: "Écrire un rapport JSON de performance (--perf-report) : temps CPU et GPU de chaque passe, médiane et 95e centile, draw calls, mémoire par catégorie ; lire la mémoire du RHI avec Device::memoryStats ; budgets mesurés."
sidebar:
  order: 7
---

Le [profiler](/guides/noyau/profilage/) donne des moyennes glissantes pendant que le programme tourne. Pour **comparer** deux
versions, deux API ou deux réglages, il faut autre chose : un fichier écrit après un nombre d'images fixé, avec les mêmes clés
à chaque lancement. C'est le rapport de performance (*performance report*), ajouté en M10 bis L15. Il s'appuie sur deux
compteurs du RHI : la mémoire par catégorie (`Device::memoryStats()`) et les draw calls (`DeviceStats::drawCalls`).

## Exemple minimal

Depuis la démo, sans fenêtre, à la taille voulue :

```bash
make all-release
apps/demo/bin/release/Orosmo --headless --size 1920x1080 --api vulkan --shadows on --perf-report /tmp/perf.json
python3 tools/perf_report.py /tmp/perf.json --passes      # le même en tableaux Markdown
```

`Orosmo` est le nom que le `Makefile` racine donne à la démo (`DEMO_NAME`), dans tout clone. La démo rend 600 images (`--perf-frames N` pour un autre nombre),
ne compte pas le premier quart (préchauffage : compilation des pipelines, premiers envois), écrit le fichier et quitte.

Dans un jeu qui passe par `app::Application` (ou l'API simple), l'option est la même :

```bash
./mon_jeu --headless --frames 600 --perf-report perf.json
```

```cpp
app::ApplicationSettings settings;
settings.perfReport = "perf.json";        // chemin vérifié par Application::create, avant la première image
settings.perfWarmupFrames = 60;            // défaut : 60 images non mesurées
settings.perfScene = "niveau-2";           // nom écrit dans le rapport (défaut : le titre)
settings.perfOptions = {{"ombres", "on"}}; // réglages à recopier dans le rapport
settings.perfGpuTimings = true;            // défaut : minuteries GPU allumées ; false : temps CPU seuls si gpuTimings est faux
```

Depuis l'API simple (`oro::Game`), les deux mêmes réglages se font dans le jeu :

```cpp
Game game("Mon jeu", argc, argv);
game.setPerfReport("perf.json");  // chemin rendu absolu et vérifié de suite (refusé : journalisé, pas de rapport) ;
                                  // vide : aucun rapport
game.setPerfWarmupFrames(60);     // défaut : 60 images non mesurées (0 à 100000)
game.addScene<Level>("level");
return game.run("level");
```

Le rapport est écrit comme avec l'option (à l'arrêt de la boucle, ou par `Application::writePerfReport()`), avec les minuteries
GPU allumées. `--perf-report` sur la ligne de commande l'emporte sur `setPerfReport`, comme `--lightmapper` sur
`setLightmapper`. Les deux se règlent avant `run()` : appelés pendant que l'application tourne, ils sont refusés (journalisé)
et les lecteurs `perfReport()` / `perfWarmupFrames()` gardent la valeur en usage.

Le rapport est écrit à l'arrêt de la boucle (limite d'images, `quit`, fenêtre fermée, sortie de `run()`), ou plus tôt par
`Application::writePerfReport()` ; un rapport écrit pendant la boucle est réécrit à l'arrêt avec les images suivantes. L'écriture
attend la fin du GPU, pour lire les mesures des dernières images. Une image en erreur (soumission refusée, scène en échec,
image non commencée sans fenêtre) interrompt la mesure : aucun rapport n'est écrit et le code de sortie le dit.

## Ce que contient le rapport

Format JSON, clés toujours dans le même ordre, nombres arrondis au dix-millième : deux lancements ne diffèrent que par les
valeurs mesurées (un `diff` montre ce qui a bougé). Extrait :

```json
{
  "format": "orosmo-perf-report", "version": 1,
  "program": "demo", "scene": "default", "api": "vulkan",
  "device": "Intel(R) Arc(tm) Graphics (MTL)", "driver": "Vulkan 1.4.354 (driver 109056006)",
  "resolution": {"width": 1920, "height": 1080}, "headless": true, "vsync": false,
  "options": {"framesInFlight": "2", "gpuTimings": "on", "shadows": "on", "...": "..."},
  "frames": {"total": 600, "warmup": 150, "measured": 450},
  "gpuTimers": true,
  "frameMs":   {"samples": 450, "median": 1.17, "p95": 1.59, "min": 0.81, "max": 1.65, "mean": 1.18},
  "cpuWorkMs": {"...": "..."}, "drawCalls": {"...": "..."}, "dispatches": {"...": "..."},
  "passes": [
    {"name": "shadow.atlas", "cpuMs": {"median": 0.12, "...": "..."}, "gpuMs": {"median": 0.44, "...": "..."}},
    {"name": "scene",        "cpuMs": {"median": 0.14, "...": "..."}, "gpuMs": {"median": 0.65, "...": "..."}}
  ],
  "passesTotal": {"cpuMedianMs": 0.25, "gpuMedianMs": 1.09},
  "memory": {"totalBytes": 166000000, "allocations": 41, "peakTotalBytes": 171000000,
             "categories": [{"name": "buffer", "bytes": 0, "allocations": 0, "peakBytes": 0}, "..."],
             "heaps": [{"size": 0, "budget": 0, "usage": 0, "deviceLocal": true}]}
}
```

| Clé | Sens |
| --- | --- |
| `frameMs` | Durée de l'image, du début de la mise à jour à la fin de la présentation (attente du GPU comprise). |
| `cpuWorkMs` | Même chose moins le temps bloqué (début d'image du périphérique et présentation) : le travail du processeur. |
| `drawCalls`, `dispatches` | Par image, comptés par le RHI à chaque `submit` (un dessin indirect compte ses `drawCount` commandes). |
| `passes[].cpuMs` | Temps processeur d'enregistrement de la passe (`RenderGraph::lastPassTimings`). |
| `options` | Réglages du lancement qui changent le coût d'une image ; `framesInFlight` en tête, lu sur le périphérique (la valeur effective). |
| `passes[].gpuMs` | Temps GPU de la passe, par horodatages (*timestamp queries*) ; `null` sans minuteries GPU. Chaque mesure arrive quelques images après sa passe et reste rattachée à l'image qui l'a produite : celles des images de mise en route ne comptent pas, celles des dernières images sont lues à l'écriture. |
| `memory` | Mémoire tenue par le RHI à la fin, par catégorie, et budgets du pilote quand il les donne (voir plus bas). `peakTotalBytes` : le plus haut total atteint pendant le lancement (*peak total*, depuis M10 bis L20 ; un rapport plus ancien ne l'a pas, le format reste en version 1). |

Chaque statistique donne la **médiane** (le cas typique) et le **95e centile** (*p95* : les à-coups), plus min, max et moyenne.

## Mémoire par catégorie

```cpp
const rhi::MemoryStats mem = device.memoryStats();
for (std::size_t i = 0; i < rhi::kMemoryCategoryCount; ++i)
{
    const auto category = static_cast<rhi::MemoryCategory>(i);
    LOG_INFO(rhi::toString(category), " : ", mem[category].bytes, " octets, pic ", mem[category].peakBytes);
}
LOG_INFO("total : ", mem.totalBytes(), " octets, pic du total ", mem.peakTotalBytes);
```

Le **pic du total** (`peakTotalBytes`) n'est pas la somme des pics des catégories : les textures peuvent culminer au
chargement et les cibles de rendu plus tard, au changement de résolution. Pour savoir combien de mémoire il faut au plus,
c'est lui qu'on lit.

| Catégorie | Ce qui y entre |
| --- | --- |
| `buffer` | Tampons créés par le moteur ou le jeu (sommets, indices, uniformes, stockage, indirect). |
| `texture` | Textures échantillonnées ou de stockage, toute leur chaîne de mips. |
| `renderTarget` | Textures de rendu et de profondeur (`kRenderTarget`, `kDepthStencil`), backbuffer hors écran compris. |
| `staging` | Tampons de transfert internes (Vulkan : anneau de 4 Mio gardé pour les envois suivants). |
| `accelerationStructure` | Structures de ray tracing matériel (Vulkan seulement). |

Vulkan compte la taille réservée par l'allocateur (alignement compris), OpenGL la taille demandée : le pilote OpenGL ne dit
pas ce qu'il réserve. Une ressource détruite reste comptée jusqu'à sa libération réelle (après `framesInFlight` images).

**Budgets du pilote.** `Capabilities::memoryBudget` est vrai sur Vulkan quand `VK_EXT_memory_budget` est présent :
`MemoryStats::heaps` donne alors, par tas, la taille, le budget accordé au programme et l'usage de tout le processus (VMA
compris). Sur OpenGL, `heaps` est vide : lire `Capabilities` avant de compter dessus.

Les compteurs coûtent un ajout atomique par création et par libération, rien par image.

## Budgets mesurés

Les temps de référence de chaque scène de la démo et de chaque effet (ombres, GI, SSR, TAAU, OIT, transmission…), à 1080p
sur un Intel Arc intégré, OpenGL et Vulkan, sont dans
[`docs/PERF_BUDGETS.md`](https://github.com/TimotheSandt/Orosmo/blob/dev/docs/PERF_BUDGETS.md), avec pour chaque chiffre la
commande, la date, le commit et la charge de la machine. Ce sont des repères, pas des seuils : aucun test n'échoue sur un temps.

## Pièges

- **Vsync.** Avec une fenêtre et la vsync, l'image dure au moins une période d'écran : la mesure dit la cadence de l'écran,
  pas le coût. Mesurer avec `--headless` (pas de vsync par construction) ou `--vsync off`.
- **Taille.** Sans `--size`, la démo sans fenêtre rend en 1280 × 720. La taille est écrite dans le rapport : comparer des
  rapports de même taille.
- **Machine chargée.** Une compilation ou un autre programme sur le GPU allonge les images. Relever la charge (`uptime`) avec
  chaque mesure, entrelacer les lancements à comparer et en faire plusieurs.
- **Binaire debug.** La validation de Vulkan et le contexte de debug d'OpenGL coûtent cher : mesurer sur un binaire release.

## Limites

- Les temps GPU par passe demandent des horodatages (`Capabilities::timestampQueries`) ; sans eux, `gpuMs` vaut `null`.
- Budgets de mémoire du pilote lus seulement sous Vulkan.
- Le rapport est écrit une fois, à la fin : pas de série temporelle (voir `TraceRecorder` pour une trace image par image).

## Voir aussi

- [Mesurer : profiler, traces, benchmarks](/guides/noyau/profilage/)
- [Options de la démo](/reference/options-demo/) : `--perf-report`, `--perf-frames`
- [RHI](/interne/rhi/) : comptage de la mémoire dans les backends
