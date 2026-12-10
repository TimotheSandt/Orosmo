---
title: Journal de développement
description: "Avancement d'Orosmo jalon par jalon et lot par lot : ce qui change, comment ça marche, images avant / après produites par le moteur, mesures et limites."
---

Ce journal suit le développement d'Orosmo. Le moteur avance par **jalons** (un thème, par exemple l'éclairage), découpés en
**lots** (une branche et une revue chacun). Chaque lot a son entrée, qui dit ce qui a changé et l'explique ; chaque jalon a
une page de synthèse, qui reprend tous ses lots, avec les comparaisons d'images et les chiffres de performance.

Ce que vous y trouverez :

- ce qui change pour qui écrit un jeu, avec les noms de l'[API simple](/guides/application/api-simple/) ;
- une explication courte de la technique ;
- des images **avant / après**, toujours des captures du moteur, sans retouche : « avant » est l'effet éteint, qui donne
  l'image d'avant le lot (chaque lot le vérifie par ses tests) ;
- des mesures, avec la machine, la résolution et la façon de mesurer ; quand le GPU servait à autre chose en même temps, elles
  sont dites indicatives ;
- les limites connues, avec leur numéro dans [`docs/GAPS.md`](https://github.com/TimotheSandt/Orosmo/blob/dev/docs/GAPS.md).

L'état officiel de chaque fonction, avec ses preuves, reste l'[état du moteur](/projet/etat/) ; le journal raconte comment on
y est arrivé.

## Entrées

| Jalon | État | Lots |
| --- | --- | --- |
| [M10 · Éclairage avancé](/journal/m10/) | en cours | [L1](/journal/m10/l1-ombres-ponctuelles/) ombres des ponctuelles · [L2](/journal/m10/l2-lumieres-surface/) lumières de surface · [L3](/journal/m10/l3-reflexions-ecran/) réflexions écran · [L4](/journal/m10/l4-penombre-variable/) pénombre variable · [L5](/journal/m10/l5-objets-lumineux/) objets lumineux · [L6](/journal/m10/l6-eclairage-global/) éclairage global · [L7](/journal/m10/l7-eclairage-precalcule/) éclairage précalculé (en relecture) · [L8](/journal/m10/l8-ombres-dediees/) ombres dédiées |

Les jalons d'avant M10 ne sont pas racontés ici : leur histoire est dans [Histoire et méthode](/histoire/) et leurs notes de
version dans les [releases](https://github.com/TimotheSandt/Orosmo/releases).
