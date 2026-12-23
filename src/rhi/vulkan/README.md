# rhi/vulkan : backend Vulkan 1.3 du RHI (M4)

Seul endroit (avec `src/rhi/opengl/`) où existent `Vk*`, `vk*`, volk et VMA. Même contrat que le backend OpenGL (`include/orosmo/rhi/device.hpp`) :
**le comportement observable (résultats, codes d'erreur, validations) doit être celui de `src/rhi/opengl/`**, qui sert de référence
(`gl_device.cpp`, `gl_encoder.cpp`) ; les tests communs (`tests/rhi/rhi_device_tests.cpp`) tournent sur les deux backends.

| Fichier | Rôle |
| --- | --- |
| `vk_device.hpp` | **Contrat interne** : structures des ressources, classe `VulkanDevice`, qui possède quoi |
| `vk_device.cpp` | instance, GPU, périphérique logique, VMA, capacités, séries de soumission, libération différée, réserves de tampons de commandes, lot et anneau de transferts |
| `vk_resources.cpp` | tampons, textures, échantillonneurs, requêtes de temps ; `update*` / `read*` synchrones |
| `vk_pipelines.cpp` | shaders (réflexion SPIR-V), dispositions de descripteurs, pipelines, groupes de liaison, cache de pipelines |
| `vk_encoder.{hpp,cpp}` | `CommandEncoder` : enregistrement, passes, barrières, `Device::submit` |
| `vk_swapchain.{hpp,cpp}` | surface, chaîne d'échange, image de fond, `beginFrame` / `present` / `resize` / `setVSync` |
| `vk_translate.hpp` | tables RHI -> Vulkan ; `vk_region.hpp` région de texture ; `vk_sync.hpp` barrières ; `vk_util.hpp` `makeStruct` |
| `vk_vma.cpp` | implémentation de VMA (une seule unité) |

## Chargement et exigences

- **volk** (vcpkg) charge Vulkan à l'exécution (`volkInitialize`, `volkLoadInstance`, `volkLoadDevice`) : le moteur ne se lie PAS au
  chargeur Vulkan. Sans chargeur ou sans GPU compatible, `createDevice` renvoie `kUnsupported` avec la raison ; les tests et
  les démos retombent sur OpenGL (RHI-04). Les fonctions sont globales : un seul pilote par processus.
- **Vulkan 1.3** exigé : rendu dynamique (`VK_KHR_dynamic_rendering`, noyau 1.3), `synchronization2`, sémaphore à chronologie,
  `hostQueryReset`. Un GPU qui ne les a pas est écarté avec la raison (liste dans le message d'erreur). Choix du GPU : discret,
  puis intégré, puis processeur (lavapipe) ; `ENGINE_VULKAN_DEVICE=<indice ou fragment du nom>` force un GPU.
- **Couches de validation** (`DeviceDesc::validation`) : `VK_LAYER_KHRONOS_validation`, plus la validation de synchronisation si
  `DeviceDesc::syncValidation` (vrai par défaut, chère : G1307) ; `ENGINE_VULKAN_SYNC_VALIDATION=0` ou `1` l'emporte. `DeviceDesc::threadValidation` (vrai par défaut ; `app::Application` et la démo la coupent en fenêtre : G1374) : de même avec `ENGINE_VULKAN_THREAD_VALIDATION`. Chaque message d'erreur ou d'avertissement est compté
  (`Device::validationErrorCount`) ; les tests exigent 0.

## Séries et libération différée

Un seul sémaphore à chronologie ; chaque soumission le fait croître de 1 (`Serial`). `destroy(handle)` retire le handle tout de
suite (il devient périmé) et met la libération en file avec la série courante : elle s'exécute quand le GPU a atteint cette
série (`collectReleases`) **et** que `framesInFlight()` images (A61 G, `DeviceDesc::framesInFlight`) ont été présentées depuis (même compteur que le backend OpenGL :
`DeviceStats::pendingDestruction` évolue pareil) ; `waitIdle` libère sans attendre d'image, les tampons de transfert internes
n'attendent que le GPU. `beginFrame` (et `present` sans `beginFrame`) attend la série de l'image N - 2 (2 images d'avance au plus).

Une ressource détruite **pendant** une image, avant la soumission de l'encodeur qui la lit, attend la dernière soumission de cette
image : `finishFrame`, appelée par `present`, relève sa série (G1390).

## Tampons de commandes

Réserves (`VkCommandPool`, sans `RESET_COMMAND_BUFFER_BIT`) en anneau : la réserve courante donne ses tampons dans l'ordre
(`acquireCommandBuffer`). À chaque `present` (et après `kCommandBuffersPerPool` tampons), on passe à une réserve dont tous les
tampons sont rendus (`retireCommandBuffer` : soumis ; `releaseUnsubmitted` : abandonnés, quel que soit leur état) et finis par le
GPU : elle est remise à zéro **en bloc** (`vkResetCommandPool`) ; sinon une réserve neuve. En régime établi : une réserve par image
en vol, aucune allocation ni remise à zéro par tampon.

## Dispositions « de repos » et barrières déduites

Chaque texture a une **disposition de repos** (`TextureRes::restLayout`), fixée à la création selon ses usages :
`kStorage` -> `GENERAL` ; sinon `kSampled` -> `SHADER_READ_ONLY` (`DEPTH_STENCIL_READ_ONLY` pour la profondeur **aussi
cible de rendu** : cette disposition exige l'usage `DEPTH_STENCIL_ATTACHMENT`, reçu seulement avec `kRenderTarget` —
VUID-VkImageMemoryBarrier2-oldLayout-01210 ; une profondeur seulement échantillonnée reste en `SHADER_READ_ONLY`) ; sinon
`kRenderTarget` -> `COLOR_ATTACHMENT` / `DEPTH_STENCIL_ATTACHMENT` ; sinon `GENERAL`. **Entre deux commandes, toute texture est
à son repos.** Une commande qui exige une autre disposition (cible de rendu, copie, mips) y fait passer l'image (transition
précise), puis la **ramène au repos avant de finir**. Conséquences : un encodeur n'a jamais à connaître l'état laissé par un
autre (pas d'état partagé entre encodeurs, un encodeur jamais soumis ne casse rien) ; l'échantillonnage dans une passe ne
demande aucune barrière ; une texture neuve (UNDEFINED) est mise au repos par le lot de transferts, en tête de la prochaine soumission.

Les barrières mémoire suivent chaque commande, jamais avant, selon ce qu'elle a pu écrire (G1342, `vk_sync.hpp`) :

- **images seules** (passe de rendu, copie vers une texture, `generateMips`, dispatch dont le shader ne déclare aucun tampon de
  stockage inscriptible) : `imageBarrier`, visible des seuls accès possibles à une image (cible, échantillonnage, stockage, copie) ;
- **tampon** (dispatch ou passe dont un shader déclare un tampon sans `readonly`, copie vers un tampon, lots de transferts, structures
  d'accélération) : `memoryBarrierAll`, tout contre tout.

Les deux attendent toutes les commandes d'avant : une commande peut écrire ce que la précédente lisait sans autre barrière. Les transitions
ne portent que les accès des deux dispositions (`accessesOf`). La différence se mesure sur un GPU Intel intégré (Mesa) : rendre chaque
passe visible aussi aux lectures de sommets, d'indices, de commandes indirectes ou du processeur coûtait environ 2 % de l'image (cause
probable : le cache de niveau 3 vidé vers la mémoire), alors qu'une image n'est jamais lue ainsi. Un tampon de stockage seulement lu se
déclare donc `readonly` dans le shader.

Pas de barrière DANS une passe : une écriture de stockage lue par un dessin suivant de la même passe n'est pas prise en charge (le RHI
l'interdit hors compute).

## Transferts

`updateBuffer` (tampon `kGpuOnly`), `updateTexture`, tampon créé avec des données : copie dans un **lot** (`batch()`), **joint en
tête de la prochaine soumission** (même `vkQueueSubmit2`, `submitWithBatch`), donc **ordonné avec les soumissions** comme
`glBufferSubData` sans attendre le GPU ni soumettre à part (une soumission par image en régime établi). Un `update*` s'applique
avant la prochaine soumission, pas à la position où un encodeur déjà enregistré l'a vu. `flushPending` ne soumet le lot seul que
quand rien d'autre ne part (`present` sans encodeur après l'envoi, `waitIdle`, lecture d'un tampon mappé, lot > 64 Mio).

- **Anneau de transfert** : blocs de `kStagingBlockSize` (4 Mio) mappés en permanence, remplis linéairement ; un bloc repart de son
  début quand le GPU a fini la dernière série qui l'a lu ; au-delà de `kStagingRetainedBlocks` blocs libres, les blocs en trop sont
  détruits. Un envoi de plus de `kStagingDedicatedThreshold` (1 Mio) prend un tampon dédié, libéré avec son lot. Décalage aligné sur
  16 octets et sur la taille d'un texel (copie vers une texture).
- **Barrières groupées** : une barrière complète en début de lot (après le travail déjà soumis) et une en fin (avant ce qui suit) ;
  entre deux copies de tampon du lot, une barrière seulement si la plage recouvre une copie précédente (la dernière écriture gagne).
  Les transitions des envois de texture n'en tiennent pas lieu (une barrière d'image ne couvre pas la mémoire des tampons).
- **Tampons `kUpload`** : `updateBuffer` écrit directement dans la mémoire mappée (`vmaFlushAllocation`), sans lot ni barrière,
  **seulement si le GPU n'utilise plus le tampon** : `BufferRes::gpuUse` garde la dernière série qui le lit ou l'écrit (soumission
  d'un encodeur qui le lie ou le copie, lot qui le copie). Sinon, copie ordonnée comme pour `kGpuOnly` : le résultat est toujours
  celui de l'ancien chemin, seul le coût change. Suivi par tampon (pas par plage) : un tampon par image en vol côté appelant,
  réécrit après le `beginFrame` qui a attendu son image, obtient l'écriture directe.
- `readTimestamps` / `timestampsReady` ne soumettent rien : seuls des encodeurs déjà soumis écrivent des horodatages ; s'ils ne sont
  pas prêts, `readTimestamps` attend la dernière série soumise.
- Compteurs internes `VulkanDevice::transferCounters()` (soumissions, blocs, tampons dédiés, barrières, réserves) : diagnostic et
  tests (`tests/rhi/vulkan_transfer_tests.cpp`).

`read*` et les copies bloquantes passent par `immediate()` (soumet après le lot, même soumission, et attend).

## Descripteurs : groupes fixes, tout tampon dynamique

Trois groupes (`kGroupCount`), liaisons < `kBindingsPerGroup` (docs/03 §4) ; groupe = `set`, liaison = `binding` du GLSL 450.

- La disposition d'un groupe vient **du shader** (réflexion SPIR-V : `ShaderInterface`), jamais du groupe de liaison, et **tout
  tampon y est `*_BUFFER_DYNAMIC`** (voir `vk_translate.hpp`). Un groupe de liaison n'a donc pas de disposition propre : une
  entrée non dynamique reçoit le décalage 0, une entrée `dynamicOffset` reçoit sa valeur de `setBindGroup`.
- `descriptorSetFor(groupe, disposition)` crée à la demande le jeu de descripteurs de ce groupe pour cette disposition et le garde
  (cache par `SetLayout::id`). Les entrées en trop du groupe sont ignorées ; une liaison absente ou d'un autre type est
  `kInvalidArgument`. Les jeux sont libérés avec le groupe.
- L'encodeur lie les jeux **au moment du dessin ou du dispatch** (pas à `setBindGroup`) : l'ordre `setPipeline` / `setBindGroup`
  est libre. Décalages dynamiques passés à `vkCmdBindDescriptorSets` : un par tampon de la disposition, dans l'ordre croissant
  des liaisons ; `setBindGroup` fournit les siens dans l'ordre des ENTRÉES du groupe (celles marquées `dynamicOffset`).
- Texture échantillonnée : `COMBINED_IMAGE_SAMPLER`, disposition = `restLayout` de la texture. Image de stockage : `GENERAL`, vue
  du niveau `mipLevel` (tableaux, cubes et 3D liés en entier, vues `2D_ARRAY` / `3D`).
- Une liaison tableau (`uniform sampler2D t[3]` en liaison `b`) prend ses éléments dans les entrées `b`, `b + 1`, `b + 2` du
  groupe, comme les emplacements plats d'OpenGL. Tampon de taille 0 : `VK_WHOLE_SIZE` (la fin du tampon, décalage dynamique déduit).
- Le pipeline exige un groupe à chaque emplacement que ses shaders utilisent : dessiner sans groupe lié à cet emplacement est
  `kInvalidArgument` (OpenGL lirait la liaison laissée par un dessin précédent ; Vulkan n'a pas de liaison par défaut).
- Réserves de descripteurs (`FREE_DESCRIPTOR_SET_BIT`, 256 jeux) créées à la demande quand la dernière est pleine.

## Liaisons déjà enregistrées

L'état d'un `VkCommandBuffer` dure d'un dessin à l'autre et d'une passe à l'autre : l'encodeur garde ce qu'il a déjà enregistré
(`recordedBindings_`, `recordedPipeline_`, `recordedVertex_`, `recordedIndex_`, `recordedPush_`, `recordedViewport_`,
`recordedScissor_`) et n'enregistre une liaison que si elle change. Chaque appel compte double en debug, où les couches de validation le vérifient.

- **Jeux de descripteurs** : un jeu N reste lié d'un pipeline à l'autre si les dispositions des groupes 0 à N et la plage de push
  constants sont les mêmes (« pipeline layout compatibility ») ; sinon les jeux à partir du premier groupe différent sont liés de
  nouveau. Les dispositions sont dédupliquées, la comparaison se fait donc par adresse. État séparé pour le graphique et le calcul.
- **Push constants** : poussées si les valeurs, la taille ou les étages changent. **Viewport et ciseau** : enregistrés au dessin.
- **Vérification d'un groupe** (`setBindGroup`, `descriptorSetFor`) : faite une fois par `resourceEpoch()`, un compteur du périphérique
  qui avance à chaque destruction (tampon, texture, échantillonneur, groupe, structure d'accélération), à `setTopLevelInstances` et
  quand l'image de fond change d'image. Une ressource détruite entre deux liaisons identiques est donc toujours relevée. **Toute
  nouvelle façon de rendre un groupe périmé doit avancer `resourceEpoch_`.**
- **Messages d'erreur** : `check(condition, code, message)` reçoit un texte littéral ou une fonction, appelée seulement en cas d'échec
  (`../lazy_message.hpp`, aussi pour OpenGL). Une commande correcte n'alloue rien.

## Shaders, pipelines et groupes de liaison (vk_pipelines.cpp)

- `createShader` n'accepte que `ShaderLanguage::kSpirv` (`createShaderFromGlsl` livre déjà du SPIR-V aux backends qui l'annoncent
  par `Capabilities::spirvShaders`). Réflexion par SPIRV-Cross (déjà dans le moteur).
- Pipelines graphiques en **rendu dynamique** (`VkPipelineRenderingCreateInfo` : formats des cibles du pipeline) ; viewport et
  ciseau dynamiques. La passe doit avoir les mêmes formats que le pipeline (sinon `kInvalidArgument` à `setPipeline`).
- Dispositions de groupe (étages réunis) et de pipeline dédupliquées (`setLayouts_`, `pipelineLayouts_`) ; un groupe inutilisé
  avant un groupe utilisé reçoit la disposition vide. Une plage de push constants (taille max des étages, étages réunis) ; à chaque
  dessin ou dispatch, toute la plage est poussée (zéros au-delà des valeurs reçues : `maintenance4` n'est pas activé).
- « Édition de liens » faite par le backend : une entrée du shader de fragments sans sortie du shader de sommets de même
  emplacement et de même type est `kParse` (comme `glLinkProgram`) ; une entrée du shader de sommets sans attribut est
  `kInvalidArgument` (Vulkan n'a pas de valeur constante par défaut).
- **Cache de pipelines (RHI-06)** : un `VkPipelineCache` partagé par toutes les créations, chargé à la création du périphérique depuis
  `<dossier>/vulkan_<vendor>_<device>.bin`, `<dossier>` = `ENGINE_VULKAN_PIPELINE_CACHE_DIR`, sinon
  `userDataDirectory()/Orosmo/pipeline_cache`. L'en-tête (`VkPipelineCacheHeaderVersionOne` : vendorID, deviceID, UUID du cache) est
  vérifié : un fichier d'un autre GPU ou pilote est ignoré. Réécrit à l'arrêt (fichier temporaire puis renommage). Pas de cache
  « même description -> même `VkPipeline` » : le backend OpenGL n'en a pas non plus (le renderer a son `PipelineCache`).

## Encodeur (vk_encoder.cpp)

- Un tampon de commandes primaire par encodeur, pris à la création ; un encodeur en erreur ou détruit sans `submit` le rend au
  recyclage (remise à zéro, jamais soumis). Mêmes validations et codes d'erreur que `GlEncoder` ; `submit` renvoie la première
  erreur, ou `kInvalidArgument` si une passe ou un groupe de debug reste ouvert.
- Passes : `vkCmdBeginRendering`, attachements en `COLOR_ATTACHMENT` / `DEPTH_STENCIL_ATTACHMENT` (transition depuis le repos,
  retour au repos à `endRenderPass`) ; viewport et ciseau couvrent la cible au début de la passe. Une tranche de texture 3D est
  une vue 2D de l'image (`2D_ARRAY_COMPATIBLE`).
- Push constants, sommets, indices et groupes sont mémorisés et liés au dessin ; le pipeline graphique est lié à `setPipeline`, le
  pipeline de calcul au dispatch.
- Dessins indirects : `vkCmdDraw*Indirect` en un appel si `multiDrawIndirect`, sinon un appel par commande.
- `generateMips` : chaîne de `vkCmdBlitImage` linéaires (refusé, `kUnsupported`, si le format n'a pas le filtrage linéaire par
  blit) ; même refus qu'OpenGL pour la profondeur et les entiers.
- Requêtes de temps : une requête Vulkan doit être remise à zéro avant d'être réécrite. Hors passe, `vkCmdResetQueryPool` juste
  avant l'écriture ; dans une passe (interdit), la remise à zéro va dans un **prologue** soumis juste avant l'encodeur, et la même
  requête ne peut pas y être écrite deux fois par le même encodeur (`kUnsupported`).
- Une ressource utilisée par un encodeur peut être détruite avant son `submit` si l'encodeur est soumis avant le `present` de la même
  image (G1390). `waitIdle` entre les deux la libère quand même : elle doit alors vivre jusqu'au `submit`.

## Structures d'accélération (vk_acceleration.cpp, EXT-03, M10 bis L1)

- **Activation** : seulement avec `DeviceDesc::enableRayQuery`, et seulement si `VK_KHR_acceleration_structure`, `VK_KHR_ray_query`,
  `VK_KHR_deferred_host_operations` et les fonctions `accelerationStructure`, `rayQuery`, `bufferDeviceAddress` (Vulkan 1.2) sont
  tous là ; VMA reçoit alors `VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT`. Sinon : mêmes extensions et même allocateur qu'avant
  (un message d'information dit ce qui manque) et `Capabilities::rayQuery` reste faux.
- **Mémoire par structure** (créée à `createAccelerationStructure`, tailles de `vkGetAccelerationStructureBuildSizesKHR`) : un tampon
  de stockage (`ACCELERATION_STRUCTURE_STORAGE`), un **scratch buffer** propre aligné sur
  `minAccelerationStructureScratchOffsetAlignment` (taille de construction, ou max(construction, mise à jour) avec `kAllowUpdate`)
  et, pour une TLAS, un tampon d'instances (`VkAccelerationStructureInstanceKHR` × `maxInstances`, aligné sur 16). Tout est libéré
  ensemble, en différé.
- **Instances** : `setTopLevelInstances` convertit les instances (adresse de la BLAS, transform, id 24 bits, mask) et les copie par
  le lot de transferts, comme `updateBuffer` (ordonné avec les soumissions).
- **Construction** : `vkCmdBuildAccelerationStructuresKHR`, entouré de deux `memoryBarrierAll` (comme dispatch et copies) : couvre
  écriture des entrées -> build, build BLAS -> build TLAS, build -> ray query d'un shader (compute ou fragment). Mise à jour en place
  (`src = dst`). L'état « construit » est posé à l'ENREGISTREMENT (un encodeur jamais soumis le fausse, G1017).
- **Descripteurs** : `VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR` (écriture par `VkWriteDescriptorSetAccelerationStructureKHR`) ;
  les réserves de descripteurs n'en prévoient que si l'extension est active. Un shader qui déclare `RayQueryKHR` est refusé
  (`kUnsupported`) sans la capacité.

## Repère (A26)

Origine en haut à gauche, y = +1 en haut en NDC, profondeur [0, 1], reverse-Z côté caméra. Vulkan : viewport à **hauteur
négative** (`{x, y + h, w, -h}`, noyau 1.1), ce qui garde `kCounterClockwise` du RHI = `COUNTER_CLOCKWISE`. Le ciseau part du haut
nativement. `readTexture` : première ligne = haut.

## Présentation

Deux chemins, même contrat (`beginFrame` renvoie l'image de fond RGBA8 UNORM à la taille du framebuffer, `kBusy` pour un
framebuffer de taille nulle ; fenêtre créée APRÈS `prepareWindowHints`, `GLFW_NO_API`) :

- **Image de la chaîne directe (G185)** : quand la surface propose `R8G8B8A8_UNORM` avec les usages de l'image de fond (cible,
  échantillonnée, source et destination de copie) — Wayland chez Mesa —, `beginFrame` acquiert l'image de la chaîne et la met dans
  l'emplacement de l'image de fond (même poignée). La première soumission qui suit attend l'acquisition ; `present` la passe en
  disposition de présentation et la présente, sans copie. Son contenu ne survit pas d'une image à l'autre (il faut redessiner
  toute l'image, ce que fait le moteur). Un second `beginFrame` sans `present` rend la même image.
- **Copie** (surface sans RGBA8, comme X11 chez Mesa, `DeviceDesc::directPresentation = false`, `setDirectPresentation(false)`
  ou `ENGINE_VK_DIRECT_SWAPCHAIN=0`, qui l'emporte) : l'image de fond est une texture RGBA8
  du périphérique ; `present()` la copie (blit, mise à l'échelle si la taille a changé) dans l'image acquise puis présente.

Le dessin direct se coupe et se rallume en cours de route (`setDirectPresentation`) : la chaîne est reconstruite à
l'acquisition suivante. À très haute cadence sans vsync, il peut scintiller sur certains compositeurs (G193) : le coupant,
on revient à la copie.

`transferCounters()` compte les deux (`directPresents`, `copiedPresents`) ; la démo les journalise à l'arrêt.

## Limites connues (voir `docs/GAPS.md`)

Barrières par nature de ressource (images ou tampons), pas par ressource ; une seule file ; états de dispositions par texture
entière (pas par niveau) ; couleurs de bord des
échantillonneurs : noir transparent, noir opaque ou blanc opaque ; D24S8 remplacé par D32S8 quand le pilote n'a pas D24S8 ;
écritures de stockage dans une passe de rendu non prises en charge ; une ressource détruite entre l'enregistrement et le `submit`
d'un encodeur qui l'utilise n'est pas protégée ; pas de cache mémoire « même description -> même pipeline » ; `drawIndexedIndirect`
refuse un décalage d'indices non nul (contrat d'OpenGL) ; structures d'accélération : un scratch buffer par structure, pas de
compaction, état « construit » posé à l'enregistrement (G1015 à G1019).
