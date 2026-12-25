---
title: "Ajouter des ombres"
description: "Activer les ombres en cascade du soleil, des projecteurs et des lumières ponctuelles, déclarer les objets qui projettent, régler l'atlas et le cache."
sidebar:
  order: 5
  label: Ombres
---

Les noms des variables (`device`, `renderer`…) et les chemins de ressources des extraits sont expliqués dans les [conventions des exemples](/demarrer/premiere-application/#conventions-des-exemples).

`rd::ShadowFeature` est un plugin qui tient à jour un atlas d'ombres : des cascades pour la première lumière
directionnelle ombrée, une vue par projecteur ombré et six vues (les faces d'un cube) par lumière ponctuelle ombrée. En mode `kCached`, la géométrie fixe est dessinée une fois dans un
cache ; quand rien ne bouge, rien n'est redessiné. Il faut trois choses : le plugin, des objets qui projettent (casters)
et des matériaux qui reçoivent.

Les exemples suivent les noms de [Dessiner une scène](/guides/rendu-3d/scene/#noms-utilisés-dans-les-exemples)
(`device`, `renderer`, `shaders`, `pipelines`, `shaderDir`, `lights`), plus `namespace as = orosmo::assets;`.

## Exemple minimal : un modèle glTF qui reçoit et projette

Le cas le plus courant : des modèles glTF (matériaux PBR) éclairés par un soleil. L'ordre compte : le plugin d'ombres doit
exister avant la création des modèles, car leurs matériaux reçoivent les liaisons de l'atlas à la création.

```cpp
// 1. Le plugin, avant les modèles et les programmes de maillage
auto created = rd::ShadowFeature::create(device, shaders, pipelines, shaderDir);
if (!created) { /* created.error().message */ }
auto added = renderer.addFeature(std::move(*created));
if (!added) { /* erreur */ }
auto *shadows = static_cast<rd::ShadowFeature *>(*added);   // non possédé : le renderer le garde

// 2. Un soleil qui projette (défaut : kNone, aucune ombre)
rd::Light sun = rd::directionalLight({0.4f, 0.8f, 0.3f} /* vers la lumière */, {1.0f, 0.96f, 0.9f}, 1.0f);
sun.shadowMode = rd::ShadowMode::kCached;
lights.addLight(sun);
if (auto r = lights.upload(); !r) { /* erreur */ }
shadows->setLights(&lights);                                 // non possédé, comme pour SceneRenderer::setLights

// 3. Les récepteurs : RenderModelOptions::shadows (aucune macro en plus n'est nécessaire)
as::TextureCache textures(device);
rd::PbrShaderCache pbr(shaders, shaderDir);
auto defaults = rd::PbrDefaults::create(device);
auto level = as::loadGltf(GET_RESOURCE_PATH("models/niveau.glb"));
if (!defaults || !level) { /* erreur */ }
as::RenderModelOptions options;
options.shadows = shadows;                                    // matériaux récepteurs (bit kPbrShadows)
auto levelRender = as::RenderModel::create(device, *level, textures, pbr, *defaults, options);
if (!levelRender) { /* erreur */ }

// 4. Les casters : chaque maillage du modèle, fixe ici (gardé dans le cache)
for (std::size_t i = 0; i < levelRender->meshCount(); ++i) {
    auto id = shadows->addMeshCaster(levelRender->mesh(i), rd::Aabb::empty(), rd::CasterMobility::kStatic);
    if (!id) { /* kUnsupported : maillage à données d'instance */ }
}
```

À chaque image, rien de plus : `levelRender->draw(renderer, camera)` entre `setCamera` et `endFrame`, comme sans ombres.
`rd::Aabb::empty()` laisse le moteur prendre la boîte que le maillage connaît (`Mesh::vertexBounds`), suivie à chaque image : elle vaut aussi
pour un personnage animé. Le maillage n'est dessiné que dans les vues d'ombre qu'il touche. Si ses sommets sont réécrits par votre code, sa
boîte est inconnue et il est dessiné dans toutes les vues.

Recevoir et projeter sont indépendants : un sol peut recevoir sans être caster, un objet peut projeter sans recevoir. Les
casters ne sont pas possédés : appelez `shadows->removeCaster(id)` avant de détruire le modèle.

Dans la démo (maillages écrits à la main, même plugin) :

```bash
apps/demo/bin/debug/main --shadows on
apps/demo/bin/debug/main --scene valley --shadows on --post full   # paysage généré par le code, portée des ombres × 1,875
```

![Vallée low poly en fin d'après-midi : le soleil bas étire les ombres des arbres et des maisons, du premier plan au lointain](../../../../assets/captures/vallee-ombres.webp)

Capture de la démo avec `--scene valley --shadows on --post full` : les quatre cascades couvrent le premier plan et les
collines du fond (150 m de portée).

## Un modèle animé (skinning)

Un modèle créé avec `RenderModelOptions::skinnable = true` et déformé par `anim::SkinnedModel` (voir
[Animer un personnage](/guides/animation/squelettes/)) se déclare de la même façon : `options.shadows` pour recevoir,
`addMeshCaster(render->mesh(i), …, rd::CasterMobility::kMovable)` pour projeter. Le caster lit le tampon de sommets du
maillage, celui que le compute de skinning réécrit au début de l'image : l'ombre suit la pose.

:::caution
En mode `kCached`, une ombre mobile n'est redessinée que si la matrice d'un caster change. Un personnage qui s'anime sur
place (bras qui bougent, même position) garde alors l'ombre d'une ancienne pose. Pour un personnage animé, donnez au soleil
`sun.shadowMode = rd::ShadowMode::kDynamic` : chaque vue due est redessinée à chaque image (sauf avec `keepUnchangedViews`, éteint par
défaut ici). Vérifié à la main avec le
programme du [tutoriel](/demarrer/tutoriel-jeu-3d/) (en `kCached`, l'ombre ne bouge plus ; en `kDynamic`, elle suit la
pose) ; aucun test automatique ni la démo ne couvrent encore ce cas.
:::

## Une foule (depuis M10 L8c)

Une foule `anim::CrowdRenderer` projette ses ombres elle-même : c'est une **source de casters** du plugin
(`rd::ShadowCasterSource`). On l'inscrit une fois, puis on donne à chaque image un élément par agent qui projette : sa boîte
posée (rejet par vue), sa révision (une autre valeur redessine les vues qui le contiennent, même en `kCached`) et, s'il en a
une, son ombre dédiée. La foule dessine ensuite ces agents dans chaque vue d'ombre avec leurs palettes (les mêmes que la passe
de scène), en un appel instancié par lot : aucune copie du modèle.

```cpp
const auto id = shadows->addSourceCaster(crowd, rd::CasterMobility::kMovable);   // une fois
// chaque image, après crowd.setAgents(...) :
std::vector<rd::ShadowSourceItem> items;
for (std::uint32_t a = 0; a < crowd.agentCount(); ++a) {
    rd::ShadowSourceItem item{.index = a, .worldBounds = crowd.agentBounds(a), .revision = crowd.agentRevision(a)};
    if (a == hero) {                                                      // ombre dédiée de cet agent, cadrée sur sa pose
        item.group = 1;
        item.center = item.worldBounds.center();
        item.radius = item.worldBounds.radius();
    }
    items.push_back(item);
}
(void)shadows->setSourceItems(id, items);
// ... shadows->removeCaster(id) avant de détruire la foule
```

Avec `app::Application` (composants), il suffit de `castShadows = true` sur les entités `kCrowd` (faux par défaut) ; un
`dedicatedRadius` positif donne au membre son ombre dédiée. Une autre source (autre genre d'objet dessiné par son propriétaire)
implémente `prepareShadowDraws` (envoi de ses instances, une fois par image) et `recordShadowDraws` (dessin dans une vue, pipeline
de base `rd::shadowCasterState()`).

## Un maillage écrit à la main

Un `rd::Mesh` au format de `mesh.vert` (position, normale, couleur) reçoit par la variante `OROSMO_SHADOWS` de `mesh.frag`,
que le plugin compile, et par le groupe 1 des ombres :

```cpp
// Macros des autres plugins (forward+, sorties auxiliaires), ou vide
std::vector<rd::Define> meshDefines = renderer.aovShaderDefines();
auto receiver = shadows->receiverProgramWith(meshDefines);   // mesh.vert + mesh.frag avec OROSMO_SHADOWS
if (!receiver) { /* erreur */ }
ground.setProgram(*receiver);                                  // ground, structure : rd::Mesh &, créés depuis
ground.setMaterialGroup(shadows->receiverGroup());              // groundData et structureData (rd::MeshData)
structure.setProgram(*receiver);
structure.setMaterialGroup(shadows->receiverGroup());

rd::Aabb bounds = rd::Aabb::empty();                           // boîte locale : positions des sommets
for (std::size_t v = 0; v + 2 < structureData.vertices.size(); v += 9)   // 9 flottants par sommet
    bounds.merge({{structureData.vertices[v], structureData.vertices[v + 1], structureData.vertices[v + 2]},
                  {structureData.vertices[v], structureData.vertices[v + 1], structureData.vertices[v + 2]}});
auto id = shadows->addMeshCaster(structure, bounds, rd::CasterMobility::kStatic);
```

Adapté de `DemoScene::init` et `registerCaster`
([`apps/demo/src/scene/demo_scene.cpp`](https://github.com/TimotheSandt/Orosmo/blob/dev/apps/demo/src/scene/demo_scene.cpp)).
Un maillage qui avait déjà un programme le remplace simplement par `setProgram(*receiver)`.

Pour un `PbrMaterial` créé à la main, passez le plugin à la création :
`rd::PbrMaterial::create(device, desc, *defaults, shadows)`, puis le programme de `material->features()`. Un matériau
qui a ses propres textures (hors PBR) ajoute les liaisons 6 et 7 à son groupe par `shadows->appendReceiverBindings(desc)`.
Un modèle glTF déjà créé sans ombres se met à jour par `levelRender->rebuildMaterials(shadows, pbr)`.

## Mobilité et mode d'ombre

La lumière porte `mobility` (`LightMobility`) et `shadowMode` (`ShadowMode`). Le caster porte `CasterMobility` :
`kStatic` (gardé dans le cache) ou `kMovable` (redessiné par-dessus le cache quand il bouge).

| Mobilité de la lumière \ mode | `kNone` | `kBaked` | `kDynamic` | `kCached` |
|---|---|---|---|---|
| `kStatic` (rien ne change) | pas d'ombre | données cuites chargées : ni direct ni ombre en temps réel (`kBaked`) ; sinon repli `kCached` | tout redessiné à chaque mise à jour | fixe en cache, mobiles par-dessus |
| `kStationary` (couleur seule) | pas d'ombre | comme `kStatic` | idem | idem |
| `kDynamic` (tout, défaut) | pas d'ombre | invalide : repli `kDynamic` | idem | cache invalidé à chaque changement |

Une lumière `kStatic` qui bouge ou change de couleur, ou `kStationary` qui bouge, est comptée dans
`ShadowStats::mobilityViolations` et avertie dans le journal ; l'ombre reste juste. `lightStatus(index)` donne le résultat
pour une lumière (`ShadowStatus` : `kRealtime`, `kBaked` quand l'[éclairage précalculé](/guides/rendu-3d/eclairage-precalcule/)
est chargé, `kBakedFallback` sans lui (averti une fois), `kUnsupportedType` pour une seconde directionnelle, `kAtlasFull`…).

## Lumières ponctuelles et projecteurs larges

Une lumière ponctuelle se déclare comme les autres : `shadowMode` suffit.

```cpp
rd::Light lampe = rd::pointLight({.position = {0, 2, 0}, .range = 12.0f});
lampe.shadowMode = rd::ShadowMode::kCached;       // fixe : la géométrie fixe est dessinée une fois
lights.addLight(lampe);
shadows->setLightParams(lights.lights().size() - 1, {.spotNear = 0.1f, .spotRange = 12.0f});   // plans de ses vues (m)
```

Elle est dessinée en six vues perspectives (les faces d'un cube : +X, -X, +Y, -Y, +Z, -Z), une tuile de l'atlas chacune, comme
un projecteur : même cache, même budget, mêmes casters. Un projecteur de plus de 85 degrés de demi-ouverture, qu'une seule
perspective ne peut pas couvrir, est ombré de la même façon, avec seulement les faces que son cône touche (cinq pour un cône de
100 degrés vers le bas). Chaque face couvre un peu plus de 90 degrés : le filtrage ne déborde jamais d'une face à l'autre, les
arêtes du cube ne se voient pas. Les six faces d'une lumière sont mises à jour la même image.

Pourquoi pas une cubemap : les six vues dans l'atlas réutilisent tout le plugin (allocation, cache, budget) et ne demandent
rien de nouveau au RHI, sur Vulkan comme sur OpenGL.

Coût : six tuiles par lumière (`pointResolution`, 512 par défaut) ; au plus `maxPointShadows` (4) lumières ombrées, les plus
prioritaires puis les plus proches, les autres en `kAtlasFull`. `ShadowStats::pointFaces` compte les faces demandées.

## Ombres dédiées

Un objet important (personnage, véhicule) peut avoir sa propre image d'ombre, cadrée sur lui et bien plus nette que la
cascade qui le couvre. Un caster maillage la demande par `setCasterDedicated(id, groupe, centre, rayon)` (sphère en
coordonnées du monde, groupe non nul ; `0` l'enlève) ; un objet d'un `ObjectSet` inscrit par `addObjectCasters` la demande
par `setObjectDedicated(id, objet, groupe, centre, rayon)`. Les casters d'un même groupe partagent l'image.

```cpp
shadows->setCasterDedicated(hero, 1, heroCenter, heroRadius);               // maillage, chaque image si l'objet bouge
shadows->setObjectDedicated(rocks, rockId, 2, rockCenter, rockRadius);     // un objet d'un ObjectSet
shadows->setCasterRevision(hero, poseHash);                                 // modèle animé : pose changée => image redessinée
```

- **Toutes les lumières ombrées** (M10 L8) : une image par lumière qui atteint la sphère. Le soleil prend une vue
  orthographique ; un projecteur ou une lumière ponctuelle prend une vue en perspective depuis la lumière, cadrée sur la
  sphère (`rd::fitSphereFromPoint`), si la sphère est dans sa portée (`spotRange`) et, pour un projecteur, dans son cône.
  Une lumière placée dans la sphère, trop près d'elle (environ 1,16 rayon à la résolution de 1024, 1,84 à 16 : le cadre a
  un bord de cinq texels) ou dont le plan proche (`spotNear`) la coupe, garde l'ombre ordinaire. La portée de l'ombre
  (`spotNear` à `spotRange`) vaut pour l'image dédiée comme pour l'ordinaire ; hors de l'image ordinaire d'un projecteur
  (bord du cône), l'image dédiée est lue quand même.
- Les vues ordinaires de cette lumière ne dessinent plus l'objet : il n'est pas compté deux fois. L'image où il devient
  dédié (ou cesse de l'être), ces vues sont redessinées aussitôt, hors budget : pas d'ombre double à son ancienne place.
- **Cache** : l'image n'est redessinée que si la matrice de la vue (objet ou lumière qui bouge), un caster du groupe ou sa
  révision change. Un modèle animé donne le hachage de sa pose par `setCasterRevision`, sinon une pose nouvelle sur place
  n'est pas vue. La première image d'une ombre dédiée sort du budget ; ses mises à jour suivantes y entrent
  (`maxViewUpdatesPerFrame`), et une image différée garde l'ancienne ombre jusqu'à sa prochaine mise à jour permise par
  le budget.
- Résolution : `dedicatedResolution` (1024), jamais réduite ; sans place dans l'atlas, l'objet garde l'ombre ordinaire
  (compté dans `dedicatedDropped`). Les plus proches de la caméra sont servies d'abord.
- Coût mesuré (tests GPU `renderer/shadows-gpu`, 1280×720, huit images de 1024 redessinées à chaque image) : voir
  l'[état du projet](/projet/etat/).

## Pénombre variable (ombres douces)

Une vraie lumière a une taille : l'ombre d'un objet est nette là où il touche le sol et devient floue en s'en éloignant, d'autant
plus que la lumière est grande. `softShadows` l'imite (PCSS, *percentage-closer soft shadows*) pour toutes les ombres : soleil,
projecteurs, lumières ponctuelles et lumières de surface. Éteint par défaut : sans lui, l'image est exactement celle du PCF.

```cpp
rd::ShadowSettings settings;
settings.softShadows = true;      // pénombre variable
settings.softSamples = 16;        // échantillons du filtre (4 à 64, arrondi au pair au-dessus)
settings.softSearchSamples = 8;   // échantillons de la recherche des bloqueurs (4 à 32, pair), une lecture de profondeur chacun
settings.softMaxRadius = 8.0f;    // rayon maximal du flou, en texels de l'atlas (1 à 32)
shadows->setSettings(settings);

// Taille de la source, par lumière (noms d'Unreal) : rayon en mètres, angle apparent du soleil en degrés.
shadows->setLightParams(lampe, {.sourceRadius = 0.3f});   // ampoule de 30 cm de rayon
shadows->setLightParams(veilleuse, {.sourceRadius = 0.02f}); // autre ponctuelle : sa propre taille, 2 cm
shadows->setLightParams(soleil, {.sourceAngle = 2.0f});   // soleil voilé, 2° de diamètre apparent
```

La taille se règle **par lumière** (l'index de `setLightParams`) : deux ponctuelles, deux projecteurs ou deux rectangles ont
chacun la leur, et une lumière sans réglage garde la taille par défaut de son type. `setLightParams` remplace tous les réglages
d'ombre de la lumière : pour ne changer que la taille, partir de `shadows->lightParams(index)`. Dans l'API simple, c'est la même
chose par entité : `lampe.setSourceRadius(0.3f)`, `soleil.setSourceAngle(2.0f)` (voir la
[référence de l'API simple](/reference/api-simple/)).

| Lumière | Taille par défaut | Réglage |
|---|---|---|
| Soleil (directionnelle) | 0,5357° de diamètre apparent (le vrai soleil) | `sourceAngle` (degrés) |
| Ponctuelle, projecteur | 0,1 m de rayon | `sourceRadius` (m) |
| Rectangle, disque | sa vraie taille (un rectangle compte comme le disque de même aire) | `sourceRadius` la remplace |

`0` donne une ombre nette. Le shader cherche d'abord les objets qui font de l'ombre autour du point, en lisant la profondeur de
l'atlas (s'il n'y en a aucun, le point est éclairé et le calcul s'arrête) ; la **profondeur moyenne** de ces bloqueurs donne la
largeur de la pénombre (PCSS classique), puis le shader floute l'ombre de cette largeur, au moins
celle du PCF (`pcfRadius`), au plus `softMaxRadius`. Le motif d'échantillons tourne d'un pixel à l'autre (`softRotate`) : un bruit
fin que l'anticrénelage temporel (TAA) lisse. Sur les faces d'une lumière ponctuelle, le flou reste dans la face (sa bande de garde
s'élargit à `softMaxRadius`) : les arêtes du cube ne se voient pas.

Coût (mesuré par les minuteries GPU du profileur, Intel Arc intégré, Mesa, 1280 × 720, un soleil, un projecteur et une
ponctuelle ombrés ; GPU partagé, valeurs indicatives) : par rapport au PCF, la passe de scène prend environ +0 à +40 % en
qualité basse (8 échantillons de filtre, 4 de recherche) et +20 à +70 % en qualité haute (16 et 8). La recherche lit une
profondeur par échantillon (cinq comparaisons avant M10 L4b), sans écart mesurable au-delà du bruit de la mesure. La pénombre se
règle donc par jeu ; elle est éteinte par défaut. Détail : `docs/STATUS.md` (« M10 lot L4b »).

## Fondu entre cascades, ombres de contact et cache qui suit la caméra

Trois réglages de M10 bis (lot L11) finissent les ombres du soleil. Le fondu et les ombres de contact sont éteints par défaut :
sans eux, l'image est exactement celle d'avant.

```cpp
rd::ShadowSettings settings;
settings.cascadeBlend = 0.1f;      // fondu entre cascades (cascade blend) : 10 % du demi-côté de la tuile, 0 à 0,5
settings.contactShadows = true;    // ombres de contact (contact shadows)
settings.contactLength = 0.25f;    // longueur de la marche vers la lumière (m)
settings.contactSteps = 12;        // pas de la marche (2 à 64)
settings.contactThickness = 0.15f; // épaisseur supposée d'un objet vu à l'écran (m)
shadows->setSettings(settings);
renderer.setDepthAsTextureEnabled(true); // les ombres de contact relisent la profondeur de la scène
```

**Fondu entre cascades.** Une cascade proche est plus fine que la suivante : à la frontière, l'ombre change brusquement de netteté
et une couture peut se voir sur un grand sol. Avec `cascadeBlend`, au bord de sa tuile, une cascade se mélange progressivement à la
suivante. Sur un sol plat, le plus grand saut d'une rangée de pixels à l'autre à la frontière passe de 127 à 29 (sur 255) avec
`0.2`, en PCF comme en PCSS. Coût : deux cascades lues dans la zone de fondu seulement.

**Ombres de contact.** Une carte d'ombre a des texels de quelques centimètres et un biais : un petit objet posé au sol (un caillou,
le pied d'une chaise) peut sembler flotter. Les ombres de contact complètent l'ombre du soleil par une courte marche **à
l'écran** vers la lumière : si un pas passe derrière un objet dessiné, le point est à l'ombre. Elles ne demandent pas de caster : tout
ce qui est dans la profondeur de la scène compte. Le moteur relit la profondeur de l'image précédente (une image de retard pour un
objet rapide) ; il faut `setDepthAsTextureEnabled(true)`, sinon le journal reçoit un avertissement et rien ne change. Seuls les
programmes compilés avec les définitions de la scène (`renderer.shaderDefines()`, ce que fait `drawMesh` sans programme ou
`shadows->receiverProgramWith(renderer.shaderDefines())`) les reçoivent. `stats().contactShadows` dit si elles étaient actives.

Avec les ombres à demi-résolution (`halfResolution`), le moteur fait cette marche avant de dessiner la scène, dans la profondeur de l'image
en cours : plus de retard, et `setDepthAsTextureEnabled` n'est plus nécessaire. Il saute aussi les carrés de l'image où aucun objet ne
dépasse sur le chemin de la lumière : un sol nu ne coûte presque rien. Une foule ou des objets pilotés par le GPU, absents de la pré-passe
de profondeur, ramènent l'ancienne méthode ; pour une foule, [`setDepthPrepass`](/guides/animation/foules/#foule-et-ombres-de-contact) l'évite.

**Définitions qui changent pendant le jeu.** `renderer.shaderDefines()` change quand la scène reçoit sa première lumière de surface, ou quand un plugin s'allume ou s'éteint (éclairage
global, ombres de contact, sorties auxiliaires). Un programme imposé par `setProgram` garde les définitions de sa compilation :
compilé avec `OROSMO_GI`, il lit la liaison 8 du groupe 0, que l'éclairage global éteint ne fournit plus, et le dessin est refusé.
Avec l'`Application`, `app.followSceneDefines(maillage)` s'en charge : avant chaque image dont les définitions ont changé, le
maillage reçoit les variantes réceptrices des définitions courantes (les formes de l'API simple y sont inscrites d'office).
L'inscription suit les programmes **en place au moment de l'appel** : posez d'abord les variantes réceptrices
(`shadows->receiverProgramWith(renderer.shaderDefines())`), puis inscrivez le maillage. Un programme à vous posé *avant*
l'inscription est donc suivi, et remplacé au prochain changement ; pour le garder, ne l'inscrivez pas, ou posez-le *après*. Ensuite,
seul le programme que l'application a posé (le même objet) est remplacé : un programme que vous posez vous-même (`setProgram`) est
gardé, même s'il est la variante des définitions courantes. Un maillage retiré des ressources est oublié à l'image suivante.

**Cache qui suit la caméra.** Avant, le cache d'une cascade était redessiné dès que la caméra bougeait d'un texel. Maintenant, pour une
lumière en mode `kCached`, le cache est recopié avec un décalage entier tant que la caméra reste dans une cellule de
`cascadeCacheTexels` texels (32 par défaut ; `0` : comportement d'avant) ; seules les bandes qui entrent dans l'image sont dessinées.
L'image est la même, octet pour octet, qu'un dessin complet ; sur dix images de glissement, la géométrie fixe n'est plus redessinée
du tout (`staticRedraws` à 0, `cacheShifts` et `stripRedraws` comptent les recopies et les bandes).

Démo : `--shadows on --contact-shadows on --cascade-blend 0.1`. Coût mesuré (indicatif, GPU partagé) : `docs/STATUS.md`,
« M10 bis lot L11 ».

## Ombres des composants de la façade

Avec la façade (`ApplicationSettings::shadows`), les composants qui ont `castShadows` inscrivent leurs casters eux-mêmes, **un
par entité** et posés à sa place : plusieurs entités qui partagent un maillage ou un modèle animé projettent chacune leur ombre
(M10 L8b ; avant, un seul caster par maillage, posé à la dernière entité). Une entité détruite, cachée, sans ombre ou qui
change de maillage retire ou refait le sien à l'image suivante. Un caster d'entité `kSingle` porte la boîte du maillage : il
n'est dessiné que dans les vues qu'il touche. Coût : un appel de dessin par entité et par vue d'ombre ; pour beaucoup d'objets
identiques, le mode `kInstanced` les réunit en un appel instancié par vue
([Façade d'application](/guides/application/facade/)).

## Réglages

| Option (`ShadowSettings`) | Type | Défaut | Effet |
|---|---|---|---|
| `atlasSize` | `uint32_t` | `4096` | Côté de l'atlas (puissance de deux) ; le cache a la même taille. |
| `minTileSize` | `uint32_t` | `64` | Taille minimale d'une tuile avant abandon de la vue. |
| `cascadeCount` | `uint32_t` | `4` | Cascades du soleil, 1 à 4. |
| `cascadeResolution` | `uint32_t` | `1024` | Résolution d'une cascade. |
| `maxDistance` | `float` | `80` | Portée des ombres du soleil depuis la caméra (m). |
| `splitLambda` | `float` | `0.75` | Découpage des cascades : 0 uniforme, 1 logarithmique. |
| `fadeFraction` | `float` | `0.1` | Fondu sur la dernière fraction de `maxDistance`. |
| `depthExtension` | `float` | `60` | Casters pris en compte vers la lumière hors de la cascade (m). |
| `cascadeUpdateInterval` | `array<uint32_t, 4>` | `{1, 1, 2, 4}` | Une cascade n'est mise à jour qu'une image sur N. |
| `maxViewUpdatesPerFrame` | `uint32_t` | `8` | Budget de vues redessinées par image. |
| `pcfRadius` | `int` | `1` | Filtrage PCF sur (2r + 1)² texels. |
| `constantBias`, `slopeBias` | `float` | `1`, `1.5` | Biais en texels (le second × tan de l'angle). |
| `normalOffset` | `float` | `1` | Décalage du récepteur le long de la normale (texels). |
| `spotResolution` | `uint32_t` | `1024` | Résolution d'un projecteur proche. |
| `maxSpotShadows` | `uint32_t` | `8` | Projecteurs ombrés au plus. |
| `pointResolution` | `uint32_t` | `512` | Côté d'une face d'une lumière ponctuelle proche (six faces). |
| `maxPointShadows` | `uint32_t` | `4` | Lumières ponctuelles (et projecteurs de plus de 85°) ombrées au plus. |
| `dedicatedResolution` | `uint32_t` | `1024` | Côté d'une ombre dédiée, par lumière ; jamais réduit. |
| `softShadows` | `bool` | `false` | Pénombre variable (PCSS) pour toutes les ombres. |
| `softSamples`, `softSearchSamples` | `uint32_t` | `16`, `8` | Échantillons du filtre et de la recherche des bloqueurs. |
| `softMaxRadius` | `float` | `8` | Rayon maximal du flou (texels de l'atlas). |
| `softRotate` | `bool` | `true` | Motif tourné par pixel (bruit) ; `false` : le même partout. |
| `cascadeBlend` | `float` | `0` | Fondu entre cascades : fraction du demi-côté de la tuile (0 à 0,5). |
| `cascadeCacheTexels` | `uint32_t` | `32` | Cellule du cache des cascades (texels) ; `0` : redessiné à chaque texel. |
| `contactShadows` | `bool` | `false` | Ombres de contact du soleil (demande la profondeur en texture). |
| `keepUnchangedViews` | `bool` | `false` | Une lumière `Dynamic` dont rien n'a changé (place, casters, sommets) garde son image d'ombre au lieu de la redessiner. `true` dans l'API simple. À laisser à `false` si un shader écrit les sommets d'un caster sans `setCasterRevision`. |
| `contactLength`, `contactSteps`, `contactThickness` | `float`, `uint32_t`, `float` | `0.25`, `12`, `0.15` | Longueur (m), pas et épaisseur (m) de la marche. |

Les réglages se passent à `ShadowFeature::create(..., settings)` ou à `setSettings`. Un changement de `atlasSize` recrée
l'atlas : `receiverGroup()` change, et chaque maillage ou matériau doit être remis à jour (`PbrMaterial::rebuild`,
`RenderModel::rebuildMaterials`).

Par lumière, `setLightParams(index, params)` règle `LightShadowParams` : `priority` (`0`, plus grand servi d'abord),
`maxResolution` (`0` : celle par défaut ; par face pour une ponctuelle), et pour un projecteur ou une ponctuelle `spotNear` (`0.1`), `spotRange` (`30`), `fadeStart`
(`40`) et `fadeEnd` (`50`, au-delà plus d'ombre) ; avec `softShadows`, `sourceRadius` (m) et `sourceAngle` (degrés, soleil) : taille de la source (négatif : par défaut).

## Statistiques

`shadows->stats()` rend un `ShadowStats` de la dernière image : `views`, `viewsUpdated`, `staticRedraws`,
`movableRedraws`, `cacheCopies`, `cacheHits`, `deferred`, `dropped`, `renderPasses`, `drawCalls`, `dedicatedViews`,
`dedicatedUpdated` (images dédiées redessinées), `shrunkViews` (vues plus petites que demandé), `cacheShifts` et `stripRedraws`
(cache des cascades recopié avec décalage, bandes dessinées), `contactShadows` (ombres de contact actives)… Sur une image où rien ne
bouge en mode `kCached`, `viewsUpdated`, `renderPasses` et `drawCalls` valent 0. La démo les journalise.

Quand l'atlas est trop petit pour les tailles demandées, les vues ordinaires sont réduites et le journal reçoit **un**
avertissement à chaque changement de la liste des vues réduites (pas un par image, ni quand seul leur ordre change) : il
nomme la lumière, la taille demandée et celle obtenue. Une ombre dédiée n'est jamais réduite : sans place, elle est
comptée dans `dedicatedDropped` et l'objet garde l'ombre ordinaire.

## Ombres des objets transparents

Un caster maillage projette par défaut une ombre pleine. `setCasterTransparency(id, {mode, alpha, cutoff})` change ce
comportement par caster (`TransparentShadowMode`) :

| Mode | Ombre | Usage |
|---|---|---|
| `kNone` | aucune | lueurs additives, particules |
| `kFull` (défaut) | pleine, `alpha` ignoré | verre très opaque |
| `kMasked` | pleine si `alpha >= cutoff`, sinon aucune | feuillage, grillages |
| `kDithered` | part d'ombre ≈ `alpha` (trame de Bayer 4×4) | verre, fumée |

`rd::defaultTransparentShadowMode(blendMode)` donne le mode conseillé pour un `BlendMode`, mais n'est jamais appliqué tout
seul. Un caster dont l'opacité s'anime doit être `kMovable`, sinon tout le cache de la vue est redessiné. Démo :
`--scene mixed --shadows on --transparent-shadow dithered`.

## Limites

- Ombres de contact : profondeur de l'image précédente (une image de retard, rien dans une zone qui vient d'apparaître), sauf avec
  `halfResolution` (profondeur de l'image en cours) ;
  soleil seulement, rien pour un objet hors de l'écran ou transparent ; fondu entre cascades : deux lectures dans la zone ; cache
  des cascades : redessiné quand la caméra sort de sa cellule (G1145 à G1148).
- Une seule lumière directionnelle ombrée ; pas d'ombres d'horizon (aucun terrain du moteur ne les utilise).
- Pénombre variable : flou borné à `softMaxRadius` texels ; toute source est vue comme un disque ; comme tout PCSS, des
  bloqueurs à des hauteurs différentes sous le même point donnent une seule pénombre, celle de leur profondeur moyenne.
- Lumières ponctuelles : au plus quatre ombrées, une seule image par face (les deux résolutions ne s'appliquent pas) ; leurs
  plans (`spotNear`, `spotRange`) ne suivent pas la portée de la lumière.
- Le mode `kBaked` sans données cuites chargées retombe sur une ombre temps réel ; avec elles, la lumière n'a pas d'ombre nette
  (sa lumière est dans les sondes, pas de *lightmaps*).
- Ombre des transparents : opacité par objet (pas par texel), pas d'ombre colorée ; les objets instanciés projettent une
  ombre pleine.
- Foules (`CrowdRenderer`, M10 L8c) : ombre pleine seulement (pas de matériau masqué ni tramé), boîtes des membres calculées
  sur le CPU et testées par vue, instances d'ombre réécrites pour chaque vue ; les pièces rigides du modèle ne sont pas dans
  la foule et ne projettent pas.
- Ombre dédiée : une lumière dans la sphère de l'objet (ou trop près, ou dont le plan proche la coupe) garde l'ombre
  ordinaire ; une image différée par le budget garde l'ancienne ombre jusqu'à sa prochaine mise à jour permise.

Détail et suivi : [État du projet](/projet/etat/).

## Voir aussi

- [Coût des effets](/guides/rendu-3d/cout-des-effets/)
- [Lumières](/guides/rendu-3d/lumieres/)
- [Objets transparents](/guides/rendu-3d/transparence/)
- [Instancing et culling](/guides/rendu-3d/instancing-culling/) (`addObjectCasters`)
