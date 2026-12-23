---
title: "Éclairage avancé : vue d'ensemble"
description: "Les effets d'éclairage de M10 côte à côte : quel effet, quand s'en servir, ce qu'il coûte au GPU et comment l'allumer avec l'API simple ou le renderer."
sidebar:
  order: 4.4
  label: Éclairage avancé
---

Le jalon M10 ajoute huit effets d'éclairage et d'ombre. Aucun n'est allumé sans demande : une scène qui ne les demande pas
garde exactement son image. Cette page dit **lequel choisir**, **ce qu'il coûte** et **comment l'allumer** ; le détail de chaque
effet est dans sa page ([Lumières](/guides/rendu-3d/lumieres/), [Ombres](/guides/rendu-3d/ombres/),
[Post-traitement](/guides/rendu-3d/post-traitement/), [Éclairage global](/guides/rendu-3d/eclairage-global/),
[Éclairage précalculé](/guides/rendu-3d/eclairage-precalcule/)).

## Voir chaque effet

La démo a une scène faite pour ça : une boîte ouverte (murs rouge et vert, sol brillant), un néon et un disque lumineux, une
lampe ponctuelle ombrée, un soleil large, un cube qui luit, un tabouret, un poteau et une sphère. Tous les effets y sont allumés ;
chacun s'éteint seul ; sans fenêtre (les captures ci-dessous), la caméra reste à la vue de départ et les images se comparent.

```bash
apps/demo/bin/debug/main --scene lighting                    # en fenêtre : touches 1 à 7 pour allumer ou éteindre, 8 pour éteindre la résolution dynamique (allumée au départ : image un peu plus douce, 60 images par seconde visées), ZQSD et clic droit pour bouger la caméra, R pour la vue de départ, Ctrl+F pour le panneau de performances, Échap pour quitter
apps/demo/bin/debug/main --scene lighting --headless --capture /tmp/avec --capture-frames 120
apps/demo/bin/debug/main --scene lighting --headless --capture /tmp/sans --capture-frames 120 --ssr off
```

En fenêtre, le panneau de performances (en haut à gauche, `Ctrl+F` pour changer de niveau) montre ce que coûte chaque effet
quand on l'éteint : FPS, temps GPU de chaque passe (les plus chères d'abord), ce qui borne l'image (GPU, vsync ou CPU) et l'état
de l'éclairage global. Pour des FPS représentatifs, prendre le binaire release et `--vsync off` : le build debug demande les
couches de validation Vulkan (sans elles installées, le backend continue sans validation), qui coûtent alors beaucoup de temps
CPU ([options de la démo](/reference/options-demo/)).

Options : `--point-shadows`, `--area-lights`, `--ssr`, `--soft-shadows`, `--emissive-lighting`, `--gi`, `--dedicated-shadows`
(`on` ou `off`), `--bake-lighting` puis `--baked-lighting on` ([options de la démo](/reference/options-demo/)). Le code de la
scène, écrit avec l'API simple, est dans `apps/demo/src/scene/lighting_scene.cpp`.

## Lequel choisir

| Effet | Quand s'en servir | API simple | Coût (voir plus bas) |
|---|---|---|---|
| Ombres des lumières ponctuelles | une lampe au milieu d'objets, une torche | `pointLight(...).setShadow(Shadow::Cast)` | six vues de l'atlas par lampe, redessinées quand quelque chose bouge |
| Lumières de surface (rectangle, disque) | néon, écran, fenêtre, plafonnier : une lumière qui a une forme et des reflets allongés | `areaLight(...)`, `diskLight(...)` | dans la passe de scène, un peu plus qu'une ponctuelle |
| Réflexions écran (SSR) | sols mouillés, métal poli, carrelage : ce qui est à l'image s'y reflète | `game.enableReflections()`, `Shape::roughness` / `metallic` | passes `post.ssr.*`, à peu près fixe pour une taille d'image |
| Pénombre variable (PCSS) | soleil voilé, lampes larges : l'ombre s'adoucit en s'éloignant de l'objet | `game.setSoftShadows(true)`, `setSourceAngle`, `setSourceRadius` | dans la passe de scène, selon la qualité des ombres |
| Objets lumineux qui éclairent | lampe, braise, panneau lumineux qui doit éclairer ses voisins | `setEmissiveLighting(true)` ou `Glow{..., true}` | quelques lumières de surface de plus |
| Éclairage global par sondes | intérieurs : la lumière rebondit, un mur rouge teinte le sol | `game.enableGlobalIllumination()`, `irradianceVolume`, `reflectionProbe` | passes `gi.*` : captures étalées sur les images, endormies quand rien ne bouge |
| Éclairage précalculé, lightmaps | décor fixe : les rebonds sans coût par image | `game.enableBakedLighting()`, `bakedLighting(file)`, `setContributeGI`, `setLightMode` | presque rien par image ; une cuisson avant (`--bake-lighting`) |
| Ombres dédiées | le héros, un objet proche de la caméra : une ombre bien plus nette | `setShadow(Shadow::Dedicated)` | une image d'ombre de 1024 par objet et par lumière, redessinée quand il bouge |

Règles simples :

- **Intérieur fixe** : éclairage précalculé (lightmaps sur les murs, sondes pour ce qui bouge) ; l'éclairage global en temps réel
  seulement si la lumière change pendant le jeu (porte qui s'ouvre, lampe qu'on allume).
- **Peu de lampes ombrées** : chaque ponctuelle ombrée dessine la scène six fois quand elle change ; quatre au plus le sont.
- **Les réflexions écran** ne voient que ce qui est à l'image : ajoutez une sonde de reflet (`reflectionProbe`) pour le reste.
- **Pénombre variable** et **ombres dédiées** sont des réglages de qualité : à proposer dans les options du jeu.

## Ce que les réflexions écran reflètent

Les réflexions écran (SSR, *screen-space reflections*) suivent chaque rayon réfléchi **dans l'image déjà dessinée** : elles ne
connaissent que ce que la caméra voit, une seule couche de profondeur par pixel.

- **Reflété** : ce qui est à l'image, devant le rayon. Un sol brillant montre les murs, les objets posés, la face visible d'une
  boule. La surface reflétée est lue en douceur (bilinéaire) ; plus le sol est rugueux et plus l'objet reflété est loin, plus le
  reflet est flou (cône de lectures, jusqu'à 8 pixels).
- **Pas reflété** : ce qui est hors du cadre, derrière la caméra, caché derrière un autre objet, ou tourné vers l'arrière. Le
  dessous d'une boule posée sur le sol n'est pas vu par la caméra : son reflet ne peut pas le montrer. Là, le reflet passe en
  douceur à la **sonde de reflet** (`reflectionProbe`, qui voit la pièce depuis son centre) ou au ciel (IBL), sans couleur fausse.
- **L'épaisseur d'un objet est inconnue** : un rayon qui passe juste derrière un bord prend la couleur de ce bord, de moins en
  moins à mesure qu'il passe loin derrière ; au-delà de `thickness` (0,5 m), il continue et peut toucher ce qui est derrière.
  C'est juste pour un poteau fin, approché pour un objet plein.
- **Rayons vers la caméra** : un miroir vu de face renverrait vers la caméra des faces arrière ; ces rayons s'effacent.
- Les reflets sont les mêmes d'une image à l'autre (ni bruit ni accumulation) : rien ne scintille à l'arrêt.

Correction de M10 bis (remarque de l'auteur sur la scène `lighting`) : avant, les rayons qui passaient derrière la boule bleue
avançaient pixel par pixel et s'arrêtaient en route (colonnes sans reflet, traînées verticales, bord du reflet en escalier), et la
couleur reflétée était celle du pixel le plus proche (aspect pixelisé). Limites restantes : `docs/GAPS.md` G1298 à G1300.

## Exemple : tout allumer

```cpp
#include <orosmo/orosmo.hpp>
using namespace oro;

struct Salle : Scene
{
    void start() override
    {
        plane({.size = {6, 1, 6}, .color = Color::grey, .roughness = 0.12f, .metallic = 0.6f}); // sol brillant (SSR)
        cube({.position = {-2, 1.5f, 0}, .size = {0.3f, 3, 4.6f}, .color = Color::red});
        cube({.position = {1, 0.25f, 1}, .size = {0.5f, 0.5f, 0.5f}, .glow = {Color::orange, 3.0f, true}}); // luit et éclaire
        Entity tabouret = cube({.position = {1, 0.75f, -0.8f}, .size = {0.7f, 0.06f, 0.7f}});
        tabouret.setShadow(Shadow::Dedicated);
        sunLight({0.35f, -1, -0.45f}).setSourceAngle(5.0f);                 // soleil large : pénombre
        pointLight({-0.1f, 1.2f, 1.6f}, Color::white, 2.0f, 18.0f).setShadow(Shadow::Cast); // portée : voir plus bas
        areaLight({0, 2.5f, -1.9f}, {0, -0.45f, 1}, 2.4f, 0.18f, Color::white, 9.0f, 12.0f); // néon
        irradianceVolume({-2, 0, -2}, {2, 3, 2.3f}, 0.6f);                   // la lumière rebondit dans la boîte
        reflectionProbe({0, 1.3f, 0}, {4, 3, 4.6f});
        placeCamera({0, 2.1f, 5.6f}, {0, 1, -0.5f});
    }
};

int main(int argc, char **argv)
{
    Game game("Salle", argc, argv);
    game.enableShadows();
    game.setSoftShadows(true);
    game.enableReflections();
    game.enableGlobalIllumination();
    game.addScene<Salle>("salle");
    return game.run("salle");
}
```

La portée (`range`) d'une ponctuelle règle aussi son éclat de près : l'atténuation est en carré inverse, ramenée à zéro à la
portée, et son coefficient vient de l'intensité et de la portée. Une lampe d'intensité 2 et de portée 6 éclaire à peine le sol à
1 m ; à portée 18, elle y fait une tache nette.

Avec le renderer seul, chaque effet est un réglage ou un plugin : `ShadowSettings::softShadows`, `ShadowFeature::setObjectDedicated`,
`rd::rectLight` / `rd::diskLight`, `rd::glowLights`, `rd::SsrFeature`, `rd::GiFeature`, `rd::LightmapFeature` (voir les pages de
chaque effet) ; la façade `app::Application` a `enableReflections`, `enableGlobalIllumination`, `loadBakedLighting`.

## Ce que ça coûte

Mesuré sur la scène de la démo (`--scene lighting`), 1280 × 720, Intel Arc intégré (Mesa 26.1.6), binaire release : pour chaque
effet, le temps GPU de toutes les passes avec tous les effets moins sans lui (10e centile des images, médiane de trois exécutions,
en ms). Le GPU servait aussi à d'autres travaux : un écart de moins de 2 ms est « dans le bruit ».

| Effet, éteint seul | Vulkan : coût | dont passe `scene` | OpenGL : coût | dont passe `scene` | Passes propres (Vulkan / OpenGL) |
| --- | ---: | ---: | ---: | ---: | --- |
| Ombres des ponctuelles (L1) | 3,4 | 2,7 | 5,5 | 1,8 | dans `shadow.atlas` (tout l'atlas : 0,35 / 0,78) |
| Lumières de surface (L2) | 6,4 | 5,9 | 4,7 | 4,2 | aucune |
| Réflexions écran (L3) | 2,7 | 1,5 | dans le bruit | dans le bruit | `post.ssr.*` : 1,42 / 1,19 |
| Pénombre variable (L4) | dans le bruit | dans le bruit | 1,9 | 0,9 | aucune |
| Objets lumineux (L5) | 7,3 | 7,0 | 10,4 | 6,6 | aucune (six lumières de surface, une par face du cube) |
| Éclairage global par sondes (L6), pendant la convergence | 5,1 | 2,4 | 31,0 | 2,3 | `gi.*` : 2,33 / 28,24 (dont `gi.capture` 0,49 / 21,73, `gi.reflection.capture` 0,72 / 5,03) ; convergé (après ≈ 3 900 images ici) : aucune passe `gi.*` |
| Précalculé au lieu des sondes (L7) | − 4,6 | − 2,0 | − 30,0 | − 1,4 | aucune passe `gi.*` |
| Ombres dédiées (L8) | 3,6 | 3,0 | 2,6 | 0,3 | dans `shadow.atlas` |
| **Tout allumé** (total des passes) | **22,2** | 17,2 | **49,6** | 18,7 | |

Ce qu'il faut en retenir :

- **Les lumières coûtent dans la passe de scène**, chaque pixel les évalue : le cube lumineux (six lumières de surface, une par
  face) coûte 7 ms à lui seul, le néon et le disque 4 à 6 ms. Un objet lumineux qui éclaire est un réglage à réserver aux
  objets qui comptent. Ces chiffres datent de M10. Depuis, le cube est une seule lumière pour le GPU, et les lampes lointaines ont un
  calcul plus court : le néon, le disque et le cube coûtent ensemble 1,4 ms au lieu de 4,1 (Vulkan, 1430 × 1683, 2026-12-22). Celles qui
  n'ont pas d'ombre peuvent aussi être calculées à demi-résolution (`game.setAreaLightHalfResolution(true)`, éteint par défaut), dès qu'il y en a assez pour que cela rapporte ; les ponctuelles et projecteurs sans ombre aussi.
- **Les réflexions écran** ont un coût fixe pour une taille d'image : 1,2 à 1,4 ms (0,15 à 0,3 ms de plus depuis la correction
  de qualité de M10 bis : seconde pyramide de profondeur, plus d'itérations le long des silhouettes).
- **L'éclairage global en temps réel** coûte 2,3 ms de passes sous Vulkan, mais 28 ms sous OpenGL, où ses captures sont lentes
  (G962), **tant que les sondes convergent** : ici 432 images après le démarrage, 756 après un changement de
  lumière (3 900 avant décembre 2026). Ensuite les sondes dorment et ces passes disparaissent. Pour un décor fixe, l'éclairage précalculé les supprime dès
  le départ.
- **Les ombres** se paient surtout à la lecture (2 à 3 ms pour une lampe ombrée ou des ombres dédiées) ; l'atlas, mis en cache,
  ne coûte que 0,35 à 0,8 ms pour toute la scène tant que rien ne bouge.

Détail par passe et données brutes : `docs/STATUS.md` (« M10 lot L9 ») et `docs/BASELINE/lighting-costs-M10-L9.json`.

## Mesurer soi-même

- Dans la démo : `--gpu-timings on` écrit à la fin le temps GPU de chaque passe du graphe sur la seconde moitié des images,
  médiane et 10e centile (sur un GPU partagé, le 10e centile approche le coût au repos).
  `python3 tools/lighting_costs.py --runs 3` (après `make all-release`) lance la scène avec tous les effets puis sans chacun,
  sous Vulkan et OpenGL, et écrit les tableaux ci-dessus (`--baked` ajoute l'éclairage précalculé, cuit d'abord). Il prend le
  binaire release de la démo, `apps/demo/bin/release/Orosmo` (nom donné par le `Makefile` racine), ou celui de `--bin`. Sans minuteries GPU (pas d'horodatages), la démo mesure ses passes sur le CPU
  et l'écrit (`Perf: pass timers source=cpu`) : le script refuse ces mesures.
- Dans un programme : `ApplicationSettings::gpuTimings = true` installe les minuteries GPU du profileur ; chaque passe est
  mesurée sous `RenderGraph/<passe>` (`core::Profiler::GetLastTime`, `GetAverageTimeMs`), la liste des passes est
  `app.scene().renderGraph().executionOrder()`.

## Limites

- Les coûts ci-dessus viennent d'un seul GPU intégré, partagé avec d'autres travaux pendant la mesure : ordres de grandeur.
- Les réflexions écran ne reflètent pas les objets instanciés ; l'éclairage global ne voit pas `heightPlane` (voir leurs pages).
- Limites de chaque effet : [État du projet](/projet/etat/).
