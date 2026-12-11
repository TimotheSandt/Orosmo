---
title: "Éclairage précalculé"
description: "Cuire une fois les sondes d'éclairage global (rebonds et lumières Baked), les écrire dans un fichier et les relire sans aucun calcul en jeu."
sidebar:
  order: 4.6
  label: Éclairage précalculé
---

Les noms des variables (`device`, `renderer`…) et les chemins de ressources des extraits sont expliqués dans les [conventions des exemples](/demarrer/premiere-application/#conventions-des-exemples).

L'[éclairage global par sondes](/guides/rendu-3d/eclairage-global/) recalcule la lumière en continu. Quand la scène et ses
lumières ne bougent pas, on peut la **cuire** (*bake*) une fois, hors du jeu, en plusieurs rebonds, puis **relire** le
résultat : aucune capture en jeu, et des lumières qui ne coûtent plus rien. C'est le « Baked Global Illumination » d'Unity et le
« Build Lighting » d'Unreal, ici avec les sondes seulement (pas de *lightmaps*, voir les limites).

## Le mode de chaque lumière

Trois modes, avec les noms d'Unity (`Light.lightmapBakeType`) et, entre parenthèses, ceux d'Unreal :

| Mode | En temps réel | Dans les données cuites |
| --- | --- | --- |
| `Realtime` (*Movable*), défaut | direct et ombre | rien : la lumière n'est pas cuite |
| `Mixed` (*Stationary*) | direct et ombre | ses rebonds |
| `Baked` (*Static*) | **rien** (aucun coût) | son direct et ses rebonds |

Le direct d'une lumière `Baked` est rangé dans les sondes qui la voient : une lumière douce, sans fuite derrière les murs, mais
sans ombre nette. Une lumière dont l'ombre doit rester nette reste `Mixed`.

## Avec l'API simple

```cpp
int main(int argc, char **argv)
{
    Game game("Pièce", argc, argv);
    game.enableBakedLighting();                       // avant run
    game.addScene<Piece>("piece");
    return game.run("piece");
}

void start() override
{
    plane({.size = {8, 1, 8}, .color = Color::white});
    cube({.position = {-1.5f, 1.5f, 0}, .size = {0.6f, 3, 6}, .color = Color::red});
    sunLight({-0.6f, -1, -0.2f}).setLightMode(LightMode::Baked);
    irradianceVolume({-3, 0, -3}, {3, 3, 3}, 1.5f);  // les sondes à cuire
    bakedLighting("lighting/piece.oglight");          // relatif : dans le dossier des assets
}
```

1. **Cuire** : dans le projet, `orosmo bake` construit le jeu puis cuit **toutes les scènes** qui déclarent un fichier, une
   exécution du jeu par scène ; chaque scène s'affiche avec sa durée et le fichier écrit (voir
   [la commande `orosmo bake`](/reference/commande-orosmo/#bake)) :

   ```bash
   orosmo bake                    # toutes les scènes
   orosmo bake piece --quality high --api opengl
   ```

   Sans l'outil, le jeu lui-même : `--bake-lighting --headless` cuit la première scène qui déclare un fichier,
   `--bake-scene piece --headless` cuit la scène `piece` ; le fichier est écrit, puis le programme s'arrête (code de sortie
   non nul si rien n'a été écrit). `--bake-quality low|medium|high` règle les rebonds et la taille des captures.
2. **Jouer** : sans ces options, le fichier est relu au démarrage de la scène ; rien n'est capturé. Fichier absent : un
   avertissement, et la scène s'affiche comme sans lui (lumières en temps réel). `make release` copie les fichiers `.oglight`
   d'`assets/` à côté de la version finale.

Sans `enableBakedLighting`, `bakedLighting` et `setLightMode` ne changent rien à l'image.

## Une lumière qui suit un chemin connu (*keyframed bake*)

Une lumière `Baked` ou `Mixed` dont le mouvement est **toujours le même** (une lampe sur un rail, un ascenseur, un lustre qui
se balance, à l'aller comme au retour) peut quand même être cuite : elle est cuite à plusieurs endroits de son chemin
(*keyframes*), et en jeu les deux cuissons les plus proches de sa position sont mélangées (*blend*).

```cpp
void start() override
{
    // ... la pièce, la grille et bakedLighting("lighting/couloir.oglight") comme plus haut
    lampe = pointLight({0, 1.2f, -2}, Color::white, 3.0f, 6.0f)
                .setLightMode(LightMode::Baked)
                .setBakedPath({{-0.6, 1.2, -2.2}, {-0.6, 1.2, 2.2}}, 5); // ligne brisée, 5 keyframes
}

void update(float dt) override
{
    temps += dt;
    lampe.setPathPosition(0.5f + 0.5f * std::sin(temps));   // t de 0 à 1 : aller et retour
}
```

- `setBakedPath(points, keyframes)` : une ligne brisée parcourue à vitesse constante, dans le repère de `setPosition` ; la lampe
  est posée au début (t = 0). Comme la contrainte *Follow Path* de Blender ou le `SplineAnimate` d'Unity.
- `setPathPosition(t)` : t de 0 (premier point) à 1 (dernier point) ; la lampe y est posée et l'éclairage cuit est le mélange des
  deux keyframes voisines. Le même t donne toujours la même lumière, à l'aller comme au retour.
- **Cuisson** : `orosmo bake` (ou `--bake-lighting`) pose la lampe à chaque keyframe (t = 0, 1/(N−1)… 1) et écrit **un fichier
  par keyframe**, nommé d'après `bakedLighting` : `couloir.k0.oglight`, `couloir.k1.oglight`… ; chacun est annoncé. Les autres
  lumières restent où elles sont.
- **Coût en jeu** : aucun calcul en plus dans les shaders ; quand t change, le mélange est fait sur le processeur (1 à 2 µs pour
  une grille de 75 sondes) et envoyé au GPU (l'image où t change coûte de 0,1 à 0,4 ms de plus sur un Intel Arc partagé,
  surtout l'envoi ; indicatif). Quand t ne change pas : rien. Fichiers : 47 Ko par keyframe pour 75 sondes.
- Une seule lumière sur un chemin par scène ; la lumière ne quitte pas son chemin (entre deux keyframes, la lumière cuite est
  une moyenne, pas un nouveau calcul : plus de keyframes, plus de précision et plus de fichiers).

## Avec le renderer

```cpp
#include <orosmo/renderer/baked_lighting.hpp>

// Cuisson : un GiFeature avec sa grille (setVolume) et ses sondes de reflet, enregistré dans le renderer.
auto bake = rd::GiBake::begin(*gi, lights, {.bounces = 4});
while (!bake->done())
{
    bake->update();
    // ... une image du renderer
}
auto data = bake->finish();                             // rd::BakedLighting : grille et sondes de reflet
(void)rd::saveBakedLighting("piece.oglight", *data);   // format « OGBL » v1

// Chargement, même sans compute shaders : GiFeature créé avec dynamicUpdates = false.
auto loaded = rd::loadBakedLighting("piece.oglight");   // std::expected : absent, tronqué, autre version
auto ids = rd::applyBakedLighting(*gi, &lights, *loaded);
```

Avec la façade : `app.bakeLighting(fichier)` pendant que l'application tourne, `app.loadBakedLighting(fichier)`,
`app.clearBakedLighting()`.

*Keyframed bake* : `app.bakeLighting(fichier, réglages, app::BakedLightPath{.light = e, .points = {...}, .keyframes = 5})`,
`app.loadBakedLighting(fichier, 5)`, `app.setBakedLightingBlend(t)` ; dans le renderer, `rd::keyframeBlend(t, n)`,
`rd::blendBakedLighting(a, b, poids, out)` et `rd::updateBakedLighting(*gi, ids, out)`, fichiers `rd::bakedKeyframePath(fichier, k)`.

## Comment ça marche

- **Rebonds** : la grille est capturée `bounces` fois en entier (4 par défaut), sans hystérésis ; chaque passe voit la grille de
  la passe d'avant, donc ajoute un rebond. Puis chaque sonde de reflet est capturée une fois sous la grille finale.
- **Lumières** : pendant la cuisson, les lumières `Realtime` n'éclairent pas les captures. À la fin, le direct de chaque lumière
  `Baked` est ajouté aux sondes qui la voient (moments de distance des sondes, comme à la lecture).
- **Relecture** : la grille et les sondes de reflet sont envoyées au GPU telles quelles ; les lumières `Baked` sont envoyées
  vides (aucun calcul dans les shaders) et n'ont plus d'ombre.
- **Déterminisme** : même scène, même machine, même pilote : mêmes octets. Entre deux GPU, de petits écarts d'arrondi sont
  possibles.
- **Temps** : boîte de Cornell (125 sondes, 8 rebonds) en 16 images, environ 0,6 s en Vulkan et 1 s en OpenGL sur un Intel Arc
  partagé (indicatif).

## Limites

- Pas de *lightmaps* : pas d'ombre nette cuite ; une lumière `Baked` donne une lumière douce, basse fréquence.
- Un fichier par scène (un par keyframe avec une lumière sur un chemin) ; `orosmo bake` lance le jeu une fois par scène.
- Une lumière `Baked` ne doit pas bouger (elle est `Static`) : sans données chargées, la déplacer donne un avertissement. Sauf
  sur un chemin déclaré (`setBakedPath`), une seule par scène.
- Les lumières `Realtime` ne rebondissent plus quand les données sont chargées ; recuire après chaque changement de la scène fixe.
- Le fichier ne vérifie pas qu'il correspond encore à la scène.
- Avec l'éclairage global (cuit compris), l'API simple dessine chaque forme seule.
- Metal non vérifié.

Détail et suivi : [État du projet](/projet/etat/).

## Voir aussi

- [Éclairage global par sondes](/guides/rendu-3d/eclairage-global/)
- [Ombres](/guides/rendu-3d/ombres/)
- [Lumières](/guides/rendu-3d/lumieres/)
