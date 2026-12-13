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
« Build Lighting » d'Unreal. Deux formes de lumière cuite, qui se complètent : les **sondes** (une grille de points qui éclairent
tout ce qui passe, objets mobiles compris) et les **lightmaps** (une texture de lumière collée sur chaque objet fixe, avec des
ombres nettes) : voir [Lightmaps avec l'API simple](#lightmaps-avec-lapi-simple).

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

## Lightmaps avec l'API simple

Une *lightmap* range la lumière cuite dans une texture dépliée sur l'objet (son second jeu d'UV, UV2). Elle garde ce que les
sondes perdent : l'**ombre nette** d'une lumière `Baked`, le dégradé au pied d'un mur, la couleur d'un mur qui déborde sur le sol.
Un objet en reçoit une quand il **contribue** à l'éclairage cuit : `setContributeGI()`, le « Contribute Global Illumination »
d'Unity (sa case *Static*), la mobilité *Static* d'Unreal.

```cpp
struct Atelier : oro::Scene
{
    void start() override
    {
        plane({.size = {6, 1, 6}, .color = Color::white}).setContributeGI();
        cube({.position = {-1.2f, 1, 0}, .size = {0.4f, 2, 5}, .color = Color::orange}).setContributeGI();
        cube({.position = {0.6f, 0.4f, 0.3f}, .size = {1.2f, 0.8f, 0.8f}, .color = Color::blue}).setContributeGI();
        sunLight({0.5f, -1, -0.3f}).setLightMode(LightMode::Baked);   // tout cuit : rien en temps réel
        ambientLight(0.15f);                                            // le ciel, cuit lui aussi
        placeCamera({2, 3, 3.5f}, {-0.2f, 0.3f, 0});
        lightmapResolution(16);                                         // texels par mètre (défaut : 10, Medium)
        bakedLighting("lighting/atelier.oglight");
    }
};

int main(int argc, char **argv)
{
    Game game("Atelier", argc, argv);
    game.enableShadows();
    game.enableBakedLighting();                       // qualité Medium par défaut
    game.addScene<Atelier>("atelier");
    return game.run("atelier");
}
```

On cuit et on joue comme pour les sondes : `orosmo bake` (ou `--bake-lighting --headless`), puis le jeu relit le fichier au
démarrage de la scène. Pas besoin de grille de sondes : sans `irradianceVolume`, seules les lightmaps sont cuites (le fichier
peut contenir les deux).

![L'atelier après la cuisson : sol blanc, mur orange et établi bleu ; ombres nettes cuites, face du mur à l'ombre éclairée par le sol, reflets orange et bleus sur le sol](../../../../assets/journal/m10/l7c7-atelier-apres.webp)

L'atelier relu avec ses lightmaps (Vulkan ; OpenGL donne la même image). En temps réel, la face du mur à l'ombre était presque
noire : la lumière rebondie du sol l'éclaire maintenant, et la couleur du mur et de l'établi déborde sur le sol.

**Ce que fait `setContributeGI()`** :

- l'objet est vu par la cuisson : il fait de l'ombre aux lumières `Mixed` et `Baked`, et leur lumière rebondit sur lui avec sa
  couleur (un objet qui ne contribue pas n'existe pas pour la cuisson) ;
- il reçoit sa lightmap, lue à la place des sondes et de l'ambiante une fois le fichier chargé ;
- il devient fixe : `Shadow::Static`, sauf s'il a choisi lui-même son mode d'ombre. Déplacé ensuite, sa lightmap est fausse
  jusqu'à la prochaine cuisson ; si la scène ne correspond plus au fichier (un objet ajouté, retiré, déplacé, redimensionné), le
  jeu le voit au chargement, écrit **un** avertissement et n'utilise pas les lightmaps (repli sur les sondes ou le temps réel).

Les cubes, sphères et plans contribuent, avec ou sans texture ; un groupe le fait pour tous ses objets :
`group("decor").setContributeGI()`. Chaque forme qui contribue est dessinée seule, avec son propre maillage (et ses UV2).

### Cuire sur le GPU (*lightmapper*)

Par défaut, les lightmaps sont calculées par le **processeur** : le fichier est le même, à l'octet, sur toutes les machines. On
peut demander au **GPU** de faire le même calcul (le *Lightmapper* d'Unity : *Progressive CPU* ou *Progressive GPU* ; dans
Blender, *Device : GPU Compute*) :

```cpp
game.enableBakedLighting();
game.setLightmapper(Lightmapper::Gpu);   // Cpu (défaut), Gpu ou Auto : API simple, depuis M10 bis L20
// ou, à la main : game.lightmapSettings().lightmapper = orosmo::renderer::Lightmapper::kGpu;
```

ou, sans toucher au code, à la cuisson : `orosmo bake --lightmapper gpu` (ou `--bake-lighting --lightmapper gpu` donné au jeu ;
l'option l'emporte sur le réglage du programme).

- Le GPU suit **les mêmes chemins** que le processeur (mêmes nombres aléatoires, mêmes échantillons) : seuls les derniers chiffres
  des calculs diffèrent, un millionième au plus. Sur la pièce des tests, le fichier cuit sur GPU est même identique à celui du
  processeur ; dans la démo, il diffère de 16 octets sur 2,5 Mo.
- Deux cuissons sur GPU, sur la même machine, donnent le même fichier. D'une carte graphique à l'autre, les derniers bits peuvent
  changer : pour un fichier identique partout (un dépôt partagé, une version publiée), gardez le processeur.
- `kGpu` sur une machine sans *compute shaders* (ou sans assez de tampons) : la cuisson se fait sur le processeur, avec un
  avertissement qui dit pourquoi. `kAuto` fait de même, avec un simple message. Une cuisson GPU qui échoue en route est refaite sur
  le processeur.
- Le journal dit quel calcul a servi : `Lightmaps baked: … lightmapper gpu, 730 ms (GPU: scene and program 135 ms, trace 537 ms…)`.
- Le GPU n'est pas toujours plus rapide : sur un portable à GPU intégré (Intel Arc), la scène de la démo cuit en 0,7 à 1,3 s sur
  le GPU, contre 0,6 à 2,3 s sur 8 threads du processeur selon ce qui tourne à côté. Il aide surtout quand le processeur est
  occupé ou qu'une carte graphique dédiée est là.

### Un modèle glTF qui contribue

Un modèle fixe (un bâtiment, une caisse, un meuble) contribue comme une forme. Il lui faut des UV2 : celles de son fichier
(`TEXCOORD_1`, dépliées dans Blender par exemple), ou celles que le moteur génère quand on le demande avec
`generateLightmapUvs`, le « Generate Lightmap UVs » de l'import d'un modèle dans Unity.

```cpp
model("props/caisse.glb", {.position = {0.2f, 0.35f, 1.6f}, .generateLightmapUvs = true}).setContributeGI();
```

Pour un objet décrit par un fichier, c'est le fichier qui le demande, et le code ne change pas :

```json
{ "version": 1, "mesh": "caisse.glb", "generateLightmapUvs": true }
```

```cpp
object("props/caisse").setContributeGI();
```

![L'atelier avec une caisse en modèle glTF, lightmaps chargées : la caisse est éclairée par sa lightmap et son ombre cuite tombe sur le sol](../../../../assets/journal/m10/l7c8-atelier-modele-apres.webp)

L'atelier avec une caisse en modèle glTF qui contribue (Vulkan ; OpenGL donne la même image).

Ce qu'il faut savoir :

- **Chaque maillage du modèle a sa lightmap.** Un modèle fait de plusieurs maillages, ou d'un même maillage posé à plusieurs
  endroits par ses nœuds, a une place par maillage dessiné. Deux objets du même fichier ont chacun les leurs : la lumière n'est
  pas la même à deux endroits.
- **Modèles fixes seulement.** Un modèle dont le fichier a un squelette (*skin*) ou une animation est refusé, avec un message :
  une lightmap est cuite pour un objet qui ne bouge pas.
- **Sans UV2**, un modèle qui contribue fait quand même de l'ombre et renvoie la lumière dans la cuisson, mais il ne reçoit pas
  de lightmap ; `setContributeGI()` le dit dans le journal.
- **Où les UV2 sont générées.** Avec `model(...)` : à chaque lecture du fichier (le dépliage prend du temps sur un gros
  maillage). Avec un fichier d'objet : une fois, par `orosmo build-assets`, et gardées dans le `.asset` ; en développement, à la
  lecture des sources.
- **Cuire avec les fichiers que le jeu lira.** Le maillage compilé d'un `.asset` n'a pas ses sommets dans le même ordre que sa
  source. Le fichier d'éclairage vérifie la géométrie : des lightmaps cuites avec les sources d'un fichier d'objet ne sont pas
  lues par la version finale (repli, un avertissement). Les modèles lus par `model("x.glb")` et les formes ne sont pas concernés.
- Les réglages par objet ci-dessous valent pour chaque maillage du modèle.

**Réglages par objet** (noms d'Unity) :

| Appel | Effet |
| --- | --- |
| `setReceiveGI(ReceiveGI::Lightmaps)` | défaut : l'objet lit sa lightmap |
| `setReceiveGI(ReceiveGI::LightProbes)` | l'objet lit les sondes, comme un objet mobile, mais fait toujours de l'ombre et rebondit dans la cuisson |
| `setLightmapScale(2)` | deux fois plus de texels par mètre pour cet objet (*Scale In Lightmap*) ; 0,5 : moitié moins |
| `setLightmapResolution(64)` | une lightmap de 64 × 64 texels quelle que soit sa taille (*Overridden Light Map Res* d'Unreal) |

**Qualité** : `enableBakedLighting(BakedLightingQuality::Preview | Medium | High)`, les préréglages du *Progressive Lightmapper*
d'Unity. Medium est le défaut.

| Qualité | Texels par mètre | Échantillons par texel | Rebonds |
| --- | --- | --- | --- |
| `Preview` | 5 | 16 | 1 |
| `Medium` (défaut) | 10 | 64 | 2 |
| `High` | 20 | 256 | 3 |

Chaque réglage reste accessible : `game.lightmapSettings()` rend les `LightmapSettings` du renderer (`texelsPerUnit`,
`directSamples`, `indirectSamples`, `environmentSamples`, `bounces`, `denoise`…), à changer avant la cuisson.
`lightmapResolution(texels)` règle la densité d'une scène. `orosmo bake --quality low|medium|high` (ou `--bake-quality`) choisit
Preview, Medium ou High pour une cuisson, en gardant la densité choisie par le jeu.

**Ce que ça coûte** : à la cuisson, le calcul se fait sur le processeur (tous les cœurs), après les sondes ; l'atelier ci-dessus
cuit en environ 4 s à 16 texels/m en Medium (Intel Arc et processeur partagés, indicatif) et donne un fichier de 2 Mio (une page
de 512 × 512 en RGBA16F). En jeu : une lecture de texture par pixel, à la place des sondes ou d'une lumière.

**Escaliers au bord des ombres** : une lightmap a une résolution ; à 16 texels/m, un texel fait 6 cm, et le bord d'une ombre
nette montre des marches. Plus de texels (`lightmapResolution`, `setLightmapScale` sur l'objet qui reçoit l'ombre, `High`) les
réduisent, au prix de la mémoire et du temps de cuisson.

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

// Cuisson : un GiFeature avec ses grilles (setVolume, ou addVolume jusqu'à 8) et ses sondes de reflet, enregistré dans le renderer.
auto bake = rd::GiBake::begin(*gi, lights, {.bounces = 4});
while (!bake->done())
{
    bake->update();
    // ... une image du renderer
}
auto data = bake->finish();                             // rd::BakedLighting : grilles et sondes de reflet
(void)rd::saveBakedLighting("piece.oglight", *data);   // format « OGBL » v2

// Chargement, même sans compute shaders : GiFeature créé avec dynamicUpdates = false.
auto loaded = rd::loadBakedLighting("piece.oglight");   // std::expected : absent, tronqué, autre version
auto ids = rd::applyBakedLighting(*gi, &lights, *loaded);
```

Avec la façade : `app.bakeLighting(fichier)` pendant que l'application tourne, `app.loadBakedLighting(fichier)`,
`app.clearBakedLighting()`.

*Keyframed bake* : `app.bakeLighting(fichier, réglages, app::BakedLightPath{.light = e, .points = {...}, .keyframes = 5})`,
`app.loadBakedLighting(fichier, 5)`, `app.setBakedLightingBlend(t)` ; dans le renderer, `rd::keyframeBlend(t, n)`,
`rd::blendBakedLighting(a, b, poids, out)` et `rd::updateBakedLighting(*gi, ids, out)`, fichiers `rd::bakedKeyframePath(fichier, k)`.

## Lightmaps, avec le renderer

Une *lightmap* (Unity : « Baked Lightmaps », Unreal : « Lightmass ») range la lumière cuite dans une texture dépliée sur chaque
objet fixe, par son second jeu d'UV (UV2, `TEXCOORD_1`). Elle garde ce que les sondes perdent : l'ombre nette d'une lumière
`Baked`, le dégradé au pied d'un mur. Le calcul se fait par *path tracing*, sur le CPU par défaut (mêmes octets sur toutes les
machines) ou sur le GPU (`GpuLightmapTracer`, voir plus bas).

| Mode de la lumière | Dans la lightmap | En temps réel |
| --- | --- | --- |
| `Baked` | direct, ombre et rebonds | rien |
| `Mixed` | rebonds seulement | direct et ombre |
| `Realtime` | rien | direct et ombre |

Le ciel (l'ambiante comprise) et l'émission des matériaux sont toujours cuits.

```cpp
#include <orosmo/renderer/baked_lighting.hpp>
#include <orosmo/renderer/lightmap_feature.hpp>

// 1. Cuire. instances : les objets fixes qui ont des UV2 ; scene : tous les triangles, matériaux, lumières et ciel.
rd::LightmapBakeInput input{.instances = instances, .scene = scene, .lightRoles = roles,
                            .settings = rd::LightmapSettings::fromQuality(rd::LightmapQuality::kMedium)};
rd::CpuLightmapTracer tracer(&tasks);
auto lightmaps = rd::bakeLightmaps(std::move(input), tracer, &tasks);     // rd::LightmapData : pages RGBA16F
rd::BakedLighting baked{.lightmaps = std::move(*lightmaps)};
(void)rd::saveBakedLighting("piece.oglight", baked);

// 2. Relire. Le plugin est ajouté une fois au renderer.
auto *feature = static_cast<rd::LightmapFeature *>(*renderer.addFeature(*rd::LightmapFeature::create(context)));
auto loaded = rd::loadBakedLighting("piece.oglight");
auto used = rd::applyLightmaps(*feature, &lights, *loaded->lightmaps, rd::lightmapSceneFingerprint(instances));
if (used && *used)
    for (std::uint32_t i = 0; i < meshes.size(); ++i)
        (void)feature->assign(*meshes[i], i);      // l'objet i lit sa place dans les pages
```

- **Objets fixes et objets mobiles.** Un maillage qui a reçu sa lightmap (`assign`) lit la lightmap, qui remplace l'ambiante et
  les sondes. Tous les autres (personnages, objets sans UV2) gardent les sondes cuites. Un pixel ne lit jamais les deux : la
  lumière n'est pas comptée deux fois.
- **Scène modifiée.** Le fichier garde une empreinte de la scène (géométrie, position, échelle de lightmap de chaque objet cuit).
  Si elle ne correspond plus, `applyLightmaps` répond `false`, écrit **un** avertissement et n'utilise pas les lightmaps : la scène
  s'affiche avec les sondes, jamais avec une lumière posée au mauvais endroit. Il reste à recuire.
- **Sans lightmap**, rien ne change : mêmes shaders, même image au pixel près.
- **Réglages** : `LightmapSettings` (`texelsPerUnit`, `indirectSamples`, `bounces`, `denoise`…), trois qualités `kPreview`, `kMedium`
  (défaut), `kHigh`.
- **Sur le GPU** : `GpuLightmapTracer` (`orosmo/renderer/lightmap_gpu_tracer.hpp`) a la même interface que `CpuLightmapTracer`.
  `makeLightmapTracer(settings, &context, &tasks)` choisit d'après `settings.lightmapper` et se replie sur le CPU quand le
  périphérique n'a pas le *compute* (`choice.used` dit lequel a servi, `choice.reason` pourquoi) :

  ```cpp
  #include <orosmo/renderer/lightmap_gpu_tracer.hpp>

  rd::LightmapSettings settings = rd::LightmapSettings::fromQuality(rd::LightmapQuality::kMedium);
  settings.lightmapper = rd::Lightmapper::kGpu;
  rd::LightmapTracerChoice choice = rd::makeLightmapTracer(settings, &context, &tasks);
  auto lightmaps = rd::bakeLightmaps(std::move(input), *choice.tracer, &tasks);
  ```

  Le tracé passe par le [tracé de rayons](/guides/avance/trace-de-rayons/) du moteur : ray queries du pilote quand le périphérique
  Vulkan les a (`DeviceDesc::enableRayQuery`), sinon la même BVH parcourue par un shader, en OpenGL comme en Vulkan.

Avec la façade `Application`, rien à écrire de plus : `bakeLighting` cuit aussi les lightmaps des entités dont le
`MeshRenderer` a `contributeGI` (maillages ajoutés par `addMesh(constructeur)` avec des UV2, `MeshBuilder::enableLightmapUvs`), et
`loadBakedLighting` les applique ; `app.setLightmapSettings(réglages)` choisit la qualité.

## Comment ça marche

- **Rebonds** : la grille est capturée `bounces` fois en entier (4 par défaut), sans hystérésis ; chaque passe voit la grille de
  la passe d'avant, donc ajoute un rebond. Puis chaque sonde de reflet est capturée une fois sous la grille finale.
- **Lumières** : pendant la cuisson, les lumières `Realtime` n'éclairent pas les captures. À la fin, le direct de chaque lumière
  `Baked` est ajouté aux sondes qui la voient (moments de distance des sondes, comme à la lecture).
- **Plusieurs volumes** (M10 bis) : chaque volume placé à la main est cuit et écrit dans le fichier, dans l'ordre d'ajout
  (`BakedLighting::volume` puis `additionalVolumes`) ; un moteur plus ancien refuse un fichier à plusieurs volumes, un fichier à
  un seul volume reste lu partout. Les cascades qui suivent la caméra ne sont pas cuites : la cuisson les éteint, et elles
  s'arrêtent quand les données sont chargées (sauf `GiCascadeSettings::keepWithBakedData`).
- **Relecture** : les grilles et les sondes de reflet sont envoyées au GPU telles quelles ; les lumières `Baked` sont envoyées
  vides (aucun calcul dans les shaders) et n'ont plus d'ombre.
- **Déterminisme** : même scène, même machine, même pilote : mêmes octets. Entre deux GPU, de petits écarts d'arrondi sont
  possibles.
- **Temps** : boîte de Cornell (125 sondes, 8 rebonds) en 16 images, environ 0,6 s en Vulkan et 1 s en OpenGL sur un Intel Arc
  partagé (indicatif).
- **Lightmaps sur GPU** : un *compute shader* refait le calcul du processeur, un point de lightmap par thread, par lots d'environ
  4 millions de rayons (pour ne pas bloquer la carte trop longtemps). Les constantes de chaque lumière sont préparées par le
  processeur avec les mêmes fonctions, et le shader reprend les mêmes formules (y compris sinus et cosinus en polynômes) : c'est ce
  qui garde l'écart au millionième.

## Limites

- Sondes : pas d'ombre nette cuite, une lumière `Baked` donne une lumière douce, basse fréquence. Pour l'ombre nette : les
  lightmaps.
- Lightmaps : formes et modèles glTF fixes ; pas les modèles animés, ni un autre niveau de détail que le modèle de base.
  `orosmo bake` lit les sources : les lightmaps d'un modèle décrit par un fichier d'objet ne sont pas lues par la version
  finale, qui lit le `.asset`. Un modèle qui ne reçoit pas de lightmap ne lit pas non plus la grille de sondes. La texture d'un objet
  rebondit avec sa couleur moyenne ; le ciel cuit est l'ambiante (pas l'image d'environnement). Un objet créé après le chargement
  n'a pas de lightmap. Ni dessins instanciés, ni foules, ni objets transparents ; pages RGBA16F sans compression.
- Une sphère est hachée au bit près : un fichier cuit sous Linux peut être refusé sous Windows ou macOS (repli propre) ; recuire
  sur la plateforme cible.
- Un fichier par scène (un par keyframe avec une lumière sur un chemin) ; `orosmo bake` lance le jeu une fois par scène.
- Une lumière sur un chemin (`setBakedPath`) : ses keyframes sont des **sondes seules**. Dans une telle scène, aucune lightmap
  n'est cuite : les objets qui contribuent (`setContributeGI`) lisent les sondes, et la cuisson le dit (un avertissement).
- Une lumière `Baked` ne doit pas bouger (elle est `Static`) : sans données chargées, la déplacer donne un avertissement. Sauf
  sur un chemin déclaré (`setBakedPath`), une seule par scène.
- Les lumières `Realtime` ne rebondissent plus quand les données sont chargées ; recuire après chaque changement de la scène fixe.
- Le fichier vérifie les objets des lightmaps (géométrie, position), pas les lumières, les matériaux ni les sondes : après un
  changement de lumière, il faut recuire.
- Avec l'éclairage global (cuit compris), l'API simple dessine chaque forme seule.
- Lightmaps sur GPU : seul le tracé passe sur le GPU (l'atlas, le débruitage et l'écriture restent sur le processeur) ; pas de
  barre d'avancement ni d'annulation ; la taille maximale d'un tampon du pilote n'est pas vérifiée avant (une très grande scène
  peut échouer, puis être cuite sur le processeur) ; essayé seulement sous Linux.
- Metal non vérifié.

Détail et suivi : [État du projet](/projet/etat/).

## Voir aussi

- [Éclairage global par sondes](/guides/rendu-3d/eclairage-global/)
- [Ombres](/guides/rendu-3d/ombres/)
- [Lumières](/guides/rendu-3d/lumieres/)
