---
title: "Modules scene, sim et app"
description: "Architecture des trois modules ajoutés en M8 : le monde d'entités maison, la simulation déterministe et son thread, la façade d'application, le module de jeu rechargeable et l'hôte des vues."
sidebar:
  order: 4
---

M8 ajoute trois modules au-dessus du rendu et de l'interface. Sources : `src/scene/README.md`, `src/sim/README.md`,
`src/app/README.md`, `docs/03-ARCHITECTURE_ET_PORTABILITE.md` §1 et §13, et les choix du découpage de M8
(`docs/QUESTIONS.md`, A79).

| Module | Niveau | Archive | Dépend de |
| --- | --- | --- | --- |
| `scene` | 6 | `libscene.a` | `core` |
| `sim` | 9 | `libsim.a` | `scene`, `core` |
| `app` | 10 (entre `sim` et `game`, **provisoire, à confirmer par l'auteur**) | `libapp.a` | tous les modules du dessous |

## scene : un ECS maison

Les composants du jeu sont définis dans une bibliothèque qui peut être déchargée. Le monde ne garde donc **aucun type C++,
aucune table virtuelle ni identifiant de type** venant d'elle : un type est enregistré par nom avec sa taille, son
alignement, sa version, sa description de champs (`core::FieldDesc` avec décalage, taille et sous-champs) et les octets de
sa valeur par défaut, tous copiés côté moteur. Une bibliothèque ECS du commerce (EnTT) garderait des identifiants issus de
la bibliothèque déchargée ; c'est la raison du choix (A79, choix 1).

- Stockage : un `ComponentPool` par type, ensemble clairsemé, octets denses et alignés, retrait par échange avec le dernier.
  Les composants sont trivialement copiables et déplacés par `memcpy`.
- Identifiants : `Entity` et `ComponentId` portent une génération ; un identifiant périmé est refusé.
- Transformations : locales en double, composées sans fonction transcendante (même résultat partout avec
  `-ffp-contract=off`) ; seules les entités sales et leurs descendants sont recalculées.
- Sauvegarde : champ par champ d'après les descriptions, en JSON ou MessagePack ; empreinte FNV-1a pour les tests de
  rejouabilité.
- Migration (`migrateComponent`) : chaque valeur est écrite avec l'ancienne description et relue par nom de champ dans la
  nouvelle ; c'est le chemin unique de GAME-03.

## sim : déterminisme et thread

`Simulation` possède le monde, un `core::Random` (PCG32, même suite partout) et les systèmes, triés par phase, ordre et nom.
L'état rejouable est : monde, générateur, numéro de pas, entrées en attente. Les systèmes n'en font pas partie.
`tools/check_deterministic_math.py` (dans `make check`) refuse horloge, `rand()` et fonctions transcendantes dans les
fichiers rejoués.

`SimulationThread` déplace la boucle sur un thread dédié. Un seul point d'échange vers le rendu : un `RenderSnapshot`
immuable, publié par `SnapshotBuffer` (trois emplacements, sans verrou). Les entrées et les événements passent par deux
`core::SpscQueue`. Aucune structure non sûre entre threads (`EventBus`, `Vfs`, `Config`, `FileWatcher`) n'est partagée ;
l'arène de pas appartient au thread de simulation. Le test concurrent tourne sous ThreadSanitizer en CI
(`make demo-test-unit SANITIZE=thread`).

## app : assembler

`app` existe parce qu'aucune couche ne pouvait assembler `platform`, `renderer`, `assets`, `anim`, `scene`, `ui` et `sim`
sans dépendre d'une couche supérieure (A79, choix 3). Si l'auteur refuse ce niveau, `GameModule` irait dans `sim` et la
façade attendrait M10.

| Partie | Rôle |
| --- | --- |
| `Application` | façade : crée et détruit dans l'ordre fenêtre, périphérique, renderers, interface, simulation, jeu, hôte de vue ; boucle d'image ; `ApplicationSettings::gpuTimings` (M10 L9) y installe les minuteries GPU du profileur |
| `SceneRenderSystem`, `render_components.hpp` | composants de rendu définis par le moteur (ressources par `core::Handle<T>`), dessinés seuls, instanciés ou en foule |
| `GameModule`, `GameContext`, `game_api.hpp` | bibliothèque de jeu : chargement (copie sous un nom unique), rechargement surveillé, migration, retour en arrière par copie du monde, version statique |
| `ParamsFile`, `ParamsHost<T>`, `Params<T>` | paramètres JSON relus à chaud |
| `ViewHost` | vues `.cui` compilées dans la bibliothèque de jeu (A79, choix 5), reconstruites et recréées à l'enregistrement |

### Cuisson de l'éclairage par l'outil

`orosmo bake` (M10 L7b) n'embarque pas le renderer : l'outil (Rust, `tools/engine-init-rs/src/bake.rs`) construit le jeu et
le lance une fois par scène. Le jeu fait tout le travail : `Game` lit `--list-scenes` et `--bake-scene <scène>` (remplacée,
pour l'`Application`, par `--bake-lighting`), démarre la scène demandée, et `Application::bakeLighting` cuit et écrit le
fichier. Avec `ORS_PROGRESS=1`, le jeu annonce sur la sortie standard `@@ors scene`, `@@ors baked <ms> <fichier>` (une ligne
par fichier, plusieurs possibles) et `@@ors bake-none` ; l'outil ne lit que ces lignes (le journal écrit aussi sur la sortie
standard).

Les *lightmaps* (M10 L7c-7) passent par le même chemin, sans rien changer à l'outil. Au début de la cuisson,
`Application::bakeLighting` rassemble les entités dont le `MeshRenderer` a `contributeGI` (`src/app/application_lightmaps.cpp`,
`gatherLightmapContributors`) : leur géométrie est celle que `addMesh(MeshBuilder)` a gardée sur le CPU (seulement les maillages
avec UV2), leur matériau une couleur moyenne, leurs lumières celles qui sont `Mixed` ou `Baked`. Les objets sont triés par leur
empreinte (géométrie, transformation, échelle) : l'ordre est le même à la cuisson et au chargement, quel que soit l'ordre de
l'ECS. À la fin de la cuisson des sondes (ou tout de suite, s'il n'y a ni grille ni sonde de reflet), `bakeLightmaps` tourne sur
le CPU et ses pages rejoignent le fichier (« OGBL » v2). M10 bis L14 : `runLightmapBake(job, context)` prend le traceur de
`renderer::makeLightmapTracer` d'après `LightmapSettings::lightmapper` (CPU par défaut ; GPU, `GpuLightmapTracer`, sur le contexte
de rendu de l'application) ; `--lightmapper cpu|gpu|auto` (`ApplicationSettings::lightmapper`, transmis par `orosmo bake`)
l'emporte ; une cuisson GPU qui échoue est refaite sur le CPU. Au chargement, `applyLightmaps` compare l'empreinte ; si elle correspond,
chaque objet reçoit son indice (`MeshRenderer::lightmapIndex`) et `SceneRenderSystem` l'attache à son maillage au dessin
(`LightmapFeature::assign`), sinon un avertissement et repli sur les sondes. Dans l'API simple, `setContributeGI` donne à la
forme son propre maillage avec UV2 (`Game::setShapeLightmapped`), dessiné seul.

Modèles (M10 L7c-8) : une entité `AnimatedModelComponent` qui contribue donne **un objet cuit par dessin** de son `RenderModel`
(nœud × primitive) : géométrie de la primitive gardée par `AnimatedModel::model()`, transformation entité × nœud, couleur moyenne
du matériau du dessin. Ces objets sont triés avec ceux des formes, par empreinte. Les UV2 viennent du fichier (`TEXCOORD_1`) ou de
`assets::generateModelLightmapUvs` (`ModelDesc::generateLightmapUvs`, clé `generateLightmapUvs` d'un fichier d'objet ; rend
`ModelLightmapUvReport` : une primitive que le dépliage refuse, triangles tous dégénérés par exemple, reste sans UV2, les suivantes
sont dépliées, un avertissement la nomme) ; un dessin sans UV2 est cuit comme occulteur, sans place. Au chargement, `applySceneLightmaps` réunit les places par entité
(`SceneRenderSystem::setModelLightmaps`) et donne au modèle la variante avec lightmap de ses programmes
(`RenderModel::setLightmapDefines`). Au dessin, le système passe les places de l'entité au modèle (`RenderModel::setItemLightmaps`),
qui règle `Mesh::setLightmap` avant chaque `drawMesh` : la place voyage dans le bloc du modèle, donc un `RenderModel` partagé par
deux entités, ou une primitive dessinée par deux nœuds, a une place par dessin sans copie de maillage. Un modèle animé (skin ou
animation) n'est pas cuit ; un autre niveau de détail que le modèle cuit, ou un modèle reconstruit, est dessiné sans lightmap.

*Keyframed bake* (M10 L7d) : `Scene::setBakedPath` garde le chemin dans l'état de la scène (`Owned::bakedPath`) et marque la
lumière (`LightComponent::bakedPath`, puis `renderer::Light::bakedPath` : `ShadowFeature` ne compte pas ses mouvements comme des
violations de mobilité). À la cuisson, `Game::applyGlobalIllumination` appelle `Application::bakeLighting(file, settings, path)` :
l'application pose la lumière à chaque keyframe (`World::setPositionNow`), attend deux images, cuit depuis une grille vide
(`GiBakeSettings::startEmpty`) et écrit `renderer::bakedKeyframePath(file, k)`, une ligne `@@ors baked` par fichier. Au jeu,
`loadBakedLighting(file, keyframes)` garde les N données ; `setPathPosition(t)` pose la lumière et appelle
`setBakedLightingBlend(t)` ; avant l'image, si t a changé, `renderer::blendBakedLighting` puis `updateBakedLighting` (sur le
processeur, sans toucher `GiFeature` ni `gi.glsl`).

Keyframes et lightmaps (G1077) : un *keyframed bake* ne cuit que les sondes. `bakeLighting(file, settings, path)` ne prépare
aucune lightmap (un avertissement si des objets contribuent) et `loadBakedLighting(file, keyframes)` retire celles d'un fichier
d'avant ; les objets qui contribuent lisent alors les sondes.

### Liaison du moteur et de la bibliothèque de jeu

La bibliothèque de jeu ne contient **pas** de copie du moteur : elle appelle celui de l'exécutable, qui exporte ses
symboles (Linux : `-rdynamic` ; macOS : bibliothèque liée avec `-undefined dynamic_lookup` ; Windows MinGW : exécutable
avec `--export-all-symbols` et bibliothèque d'import, limite de 65 535 symboles). Le journal, les registres et le monde vus
par le jeu sont donc ceux de l'hôte. `make check` (`tools/check_game_static.py`) vérifie sur le binaire que la bibliothèque
n'a aucun état (règle 13).

### Version finale

Avec `OROSMO_GAME_STATIC`, `OROSMO_GAME_EXPORT` déclare une fonction ordinaire, `GameModule::fromApi` démarre la table liée
et `view_reloader.cpp` n'est pas compilé : l'exécutable final n'a aucun symbole de `DynamicLibrary`, `GameModule::load`
ni de rechargement des vues (vérifié par `nm` dans `make demo-test` et `make e2e-init`).

## Points à confirmer par l'auteur

- Le niveau `app` lui-même (choix 3).
- Les vues rechargées par la bibliothèque de jeu plutôt qu'un interpréteur du langage (choix 5).

## Voir aussi

- [Couches et modules](/interne/couches/)
- [Entités, composants et transformations](/guides/scene/entites-composants/), [Simulation à pas fixe](/guides/scene/simulation/),
  [Logique de jeu rechargeable](/guides/scene/logique-rechargeable/), [La façade app::Application](/guides/application/facade/)
