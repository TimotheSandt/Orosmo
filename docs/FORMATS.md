# Formats pris en charge (M6)

Ce que le module `assets` (`include/orosmo/assets/`, `src/assets/README.md`) lit et écrit, et ses limites. Les preuves sont les
tests de `tests/assets/` et `tests/anim/`, et la démo `--scene anim` (`apps/demo/src/Scene/anim_scene.cpp`).

## glTF 2.0 (`model.hpp`, `render_model.hpp`)

Lecture : `loadGltf` (`.gltf` avec tampons et images externes ou en data URI, `.glb` binaire), `parseGltf` (octets en mémoire),
par cgltf. Écriture : `saveGltf` (`.glb` en un fichier, ou `.gltf` + `<nom>.bin` ; les images incluses vont dans le `.bin`, les
images externes restent des URI relatives).

| Pris en charge | Détail |
| --- | --- |
| Géométrie | primitives triangles (bandes et éventails convertis en listes), indexées ou non ; `POSITION`, `NORMAL`, `TANGENT`, `TEXCOORD_0/1`, `COLOR_0`, `JOINTS_0`, `WEIGHTS_0` ; accesseurs normalisés et quantifiés (`KHR_mesh_quantization`) |
| Matériaux | métal/rugosité (facteurs et cartes : couleur de base, métal/rugosité, normale, occlusion, émission) ; modes alpha `OPAQUE`, `MASK`, `BLEND` ; double face ; `KHR_materials_unlit` ; `KHR_materials_emissive_strength` |
| Extensions de matériau, en données (M10 bis L3) | `KHR_materials_clearcoat` (`clearcoatFactor`, `clearcoatTexture`, `clearcoatRoughnessFactor`, `clearcoatRoughnessTexture`, `clearcoatNormalTexture` et son `scale`), `KHR_materials_sheen` (`sheenColorFactor`, `sheenColorTexture`, `sheenRoughnessFactor`, `sheenRoughnessTexture`), `KHR_materials_transmission` (`transmissionFactor`, `transmissionTexture`), `KHR_materials_volume` (`thicknessFactor`, `thicknessTexture`, `attenuationDistance`, `attenuationColor`), `KHR_materials_ior` (`ior`) : lus et écrits champ par champ (`MaterialData::clearcoat`, `sheen`, `transmission`, `volume`, `ior`), défauts de Khronos, acceptés aussi dans `extensionsRequired`. Une distance d'atténuation absente (infinie) vaut 0 dans `VolumeData`. À l'écriture : extension présente si le matériau l'a (`std::optional`), `KHR_materials_ior` seulement si `ior` ≠ 1,5. **Rendus** depuis M10 bis L8 : `clearcoat` et `sheen` (`RenderModel` → `PbrMaterial`, `src/renderer/README.md`) ; `transmission`, `volume`, `ior` depuis M10 bis L9 (réfraction en espace écran, `src/renderer/README.md`, « Transmission et volume » ; G1160 à G1169). La parallaxe (`MaterialData::parallax`) n'a pas d'extension glTF : ni lue ni écrite |
| Textures | images PNG ou JPG incluses, images externes (chemin rendu absolu, lues par le `TextureCache`) ; une image KTX2 référencée par `KHR_texture_basisu` est lue si l'extension n'est pas « requise » ; échantillonneurs (adressage, filtre plus proche) |
| Scène | nœuds TRS (les matrices sont décomposées), hiérarchie, scènes et scène par défaut ; caméras perspective et orthographique ; `KHR_lights_punctual` (directionnelle, ponctuelle, spot) |
| Animation | peaux (articulations, matrices de liaison inverses) ; animations de translation, rotation et échelle, interpolations `STEP`, `LINEAR` (slerp) et `CUBICSPLINE` ; skinning GPU (`anim::SkinnedModel`, compute) et foules (`anim::CrowdRenderer`, vertex shader) |

| Non pris en charge | Comportement |
| --- | --- |
| Extension inconnue listée dans `extensionsRequired` (dont Draco, `EXT_meshopt_compression`, `KHR_texture_basisu` requis) | refus `kUnsupported` |
| Cibles de forme (morph targets, pistes `weights`) | ignorées (ANIM-05, G198) |
| `KHR_texture_transform` (pour toutes les cartes, G1021) ; autres extensions de matériau (`specular`, `iridescence`, `anisotropy`, `dispersion`, `diffuse_transmission`, `variants`, `pbrSpecularGlossiness`, G1023) | ignorées ; refus `kUnsupported` si elles sont requises |
| Plus de 4 influences par sommet (`JOINTS_1` / `WEIGHTS_1`) | ignorées, avec un avertissement |
| Primitives de points et de lignes | ignorées, avec un avertissement |
| Rendu : `TEXCOORD_1` pour une carte | lue avec `TEXCOORD_0`, avec un avertissement (un seul jeu d'UV, G195) |
| Rendu : `wrapT` différent de `wrapS` | un seul mode d'adressage par texture (celui de `wrapS`, G195) |
| Rendu : tangentes absentes | calculées par triangle (pas MikkTSpace, G195) ; transparents `BLEND` non triés |
| Rechargement à chaud d'un modèle | non (textures seulement, G200) |

## Images (`image_loader.hpp`, `texture_cache.hpp`)

PNG, JPG, TGA, BMP décodés par stb en RGBA8 (première ligne = haut, A26) ; PNG 16 bits réduit à 8 bits. Usage (`TextureRole`) :
couleur en `kRGBA8Srgb`, données et normales en `kRGBA8Unorm` ; mips générés sur le GPU (filtrés dans l'espace linéaire). Pas
d'image HDR ici (les environnements de l'IBL viennent d'ailleurs, G197). Écriture : PNG (`renderer::savePng`, captures).

Rechargement (ASSET-05) : `TextureCache::reloadChanged()` relit les fichiers dont la date ou la taille a changé. Même taille et même
nombre de niveaux : envoi en place (handle conservé) ; sinon la texture est recréée et les matériaux qui la lient reconstruisent
leur groupe (la démo `--scene anim` reconstruit alors ses modèles). Un fichier illisible garde l'ancienne texture.

## KTX2 (`ktx2.hpp`, libktx)

| Contenu du fichier | Chargé comme |
| --- | --- |
| Basis Universal (UASTC ou ETC1S) | transcodé selon `Capabilities` : BC7 (`bc7Textures`), sinon ASTC 4x4 (`astcTextures`), sinon RGBA8 ; variante sRGB pour la couleur |
| BC7, ASTC 4x4 | envoyé tel quel si le périphérique l'échantillonne, sinon `kUnsupported` |
| RGBA8 | envoyé tel quel |
| Autres formats | `kUnsupported` |

Écriture : `encodeKtx2` (UASTC niveau 0 à 4 ou RGBA8, supercompression zstd, mips filtrés sur le CPU), déterministe.
Limites (G200) : KTX2 2D seulement (pas de tableaux, cubes ni 3D) ; replis ASTC et RGBA8 vérifiés sur CPU seulement ; textures
compressées non relisibles (`readTexture`) et sans mips générés (ceux du fichier sont utilisés).

## `.omesh` : maillages cuits (`bake.hpp`, meshoptimizer)

Format binaire du moteur produit par `bakePrimitive` + `writeBakedMesh`, relu par `readBakedMesh` (bornes vérifiées partout).
Petit-boutiste : « OMSH », version u32 (= 2 depuis M10 L7c-1 ; la version 1 reste lisible), nombre de primitives u32 ; puis par
primitive : matériau (i32), bornes (6 float32), nombre de sommets, masque d'attributs, liste des LOD (nombre d'indices de chacun),
flux de sommets, indices u32 de chaque LOD.

Masque d'attributs : bit 0 quantifié, 1 normales, 2 tangentes, 3 uv0, 4 uv1, 5 couleurs, 6 articulations, 7 poids, 8 (version 2) uv1
en unorm16 ; tout autre bit est refusé (`kParse`), le bit 8 aussi en version 1 ou sans uv1 quantifiées.

Sommets quantifiés : positions 3 x float32, normales et tangentes 4 x snorm16, uv0 2 x half, uv1 2 x unorm16 si toutes ses valeurs
sont dans [0, 1] (UV2 des lightmaps : un pas de 1/65535 partout) sinon 2 x half (bit 8 à 0, comme en version 1), couleurs
4 x unorm8, articulations 4 x u16, poids 4 x unorm16 (sans quantification : normales, tangentes et UV en float32). Version 1 : uv1
toujours en half ; un tel fichier est lu tel quel (`UvEncoding::kHalf`).

UV2 (M10 L7c-1, `lightmap_uv.hpp`) : avec `BakeOptions::generateLightmapUvs`, une primitive sans `TEXCOORD_1` reçoit des UV2
générées par xatlas (charts sans recouvrement, dans [0, 1]², `packMargin` texels entre eux), une fois, à la cuisson ; un
`TEXCOORD_1` présent est gardé. `orosmo-assets` le demande pour les objets statiques (`shadow.static`). Mêmes entrées, mêmes octets
sur une plateforme (entre plateformes : G1006).

Étapes de la cuisson : dédoublonnage, ordre pour le cache
de sommets, surdessin, ordre mémoire, LOD par simplification. Erreurs : `kParse` (tronqué, magie, indices hors bornes),
`kVersionMismatch` (version inconnue).

Limites (G200) : bibliothèque seulement (pas d'exécutable `orosmo-bake`) ; LOD guidés par les positions (coutures d'UV ou de
normales possibles) et partageant les sommets du LOD 0 ; peaux non reconstruites ; flottants IEEE supposés.

## Objets et groupes : `*.object.json`, `*.group.json`, `.asset` (API-19 à 21, `object_desc.hpp`, `object_asset.hpp`)

**Sources JSON** (schéma `version: 1`) : champs et priorité dans `object_desc.hpp` (en-tête) et dans le guide
`site/src/content/docs/guides/contenus/objets-et-groupes.md`. Champ absent = non défini ; `null` refusé ; champ inconnu ignoré avec
un avertissement ; `version` plus récente que le moteur : `kVersionMismatch`. Chemins relatifs au fichier, `/`, jamais hors du
dossier d'assets.

**Fichier compilé `.asset`** (conteneur de `core/container.hpp`, petit-boutiste, déterministe) :

| Octets | Contenu |
| --- | --- |
| 0 à 63 | en-tête : `OROASSET`, `formatVersion` u32 (2 depuis M10 L7c-1 ; 1 avant, toujours lisible), `minReader` u32 (2), `kind` u8 (1 objet, 2 groupe), drapeaux u32 (0), nombre de sections u32, CRC-32 de la table, décalage de la table (64), taille de la table, taille du fichier, CRC-32 des 56 premiers octets |
| 64 + 32 x i | table : étiquette u32, drapeaux u32 (bit 0 : optionnelle), décalage u64, taille u64, CRC-32 de la section |
| ensuite | sections alignées sur 16 octets, remplissage à zéro |

Sections d'un objet : `META` (JSON compact, clés triées : nom, échelle, réglages d'ombre, structure du modèle, niveaux `lod` / `shadowLod`
avec leur distance), `MESH` (un `.omesh` par niveau source), `TEXT` (une texture KTX2 par image et par usage : couleur sRGB, données et
normales linéaires), `GLTF` (objet animé : le glTF d'origine en `.glb`). Version 2 (M10 L7c-1) : les sections `MESH` sont des
`.omesh` version 2 (uv1 en unorm16) et un objet statique y a ses UV2 générées ; un fichier de version 1 (`.omesh` version 1) est lu
tel quel, un lecteur de version 1 refuse un fichier de version 2 (`minReader`, `kVersionMismatch`). Un groupe n'a que `META` : index (nom, emplacement, entrées avec
chemin du `.asset`, empreinte FNV-1a 64 bits et taille du fichier, repère local, réglages d'objet fixés par le groupe `params` et, depuis
le lot 22, `own` : les réglages d'ombre que le fichier de l'objet définit lui-même ; à la racine, `defaults` : ceux du groupe, qui deviennent
les réglages du `oro::Group` chargé ; deux champs facultatifs, `formatVersion` inchangé, G667). Depuis le lot 24, la clé facultative
`receive` (booléen : l'objet reçoit les ombres, `shadow.receive` de la source) peut figurer parmi les réglages d'ombre de `META`, de
`params`, de `own` et de `defaults` ; absente (fichier plus ancien) : l'objet reçoit, `formatVersion` inchangé.

**META d'un objet, version 2 (M10 bis L3).** La clé `version` du JSON de `META` (distincte de `formatVersion` du conteneur) passe de 1
à 2 (`kObjectMetaVersion` dans `object_asset.cpp`). Ajouts, tous facultatifs : dans la structure d'un modèle cuit, chaque matériau peut
porter `clearcoat` (`factor`, `roughnessFactor`, cartes `texture`, `roughnessTexture`, `normalTexture`), `sheen` (`colorFactor`,
`roughnessFactor`, `colorTexture`, `roughnessTexture`), `transmission` (`factor`, `texture`), `volume` (`thicknessFactor`,
`attenuationDistance` (0 = infinie), `attenuationColor`, `thicknessTexture`), `ior` (seulement s'il diffère de 1,5) et `parallax`
(`heightScale`, `minSteps`, `maxSteps`, carte `heightMap`) ; les cartes sont des sections `TEXT` (sRGB pour `sheen.colorTexture`, normale
pour `clearcoat.normalTexture`, données pour les autres). À la racine : `emissiveLighting` (booléen, A133) ; pour une forme ou un objet
animé, `material` (réglages de `material.clearcoat` … `material.parallax` du fichier source, clés présentes seulement si données) et
`heightMap` (index de la section `TEXT` de la carte de hauteur) — un maillage cuit les porte déjà dans ses matériaux, comme `tint`.
Lecture : une `META` de version 1 reste lue (clés absentes : aucune extension, `ior` 1,5, `emissiveLighting` faux) ; une version plus
récente que 2 : `kVersionMismatch` (« recompilez les assets »). Un moteur d'avant ce lot refuse donc un objet compilé ici (META 2) au
lieu de perdre ses réglages en silence. `formatVersion` du conteneur n'est pas touché (M10 L7c-1 le change pour `.omesh`). Lecture : tout est
vérifié avant usage (magie, CRC, tailles, indices) ; aucune lecture hors tampon (tests de troncature à chaque octet).
Même plateforme, mêmes sources : mêmes octets (`tests/assets/object_asset_tests.cpp`) ; entre plateformes, non vérifié (G651).

## Préchargement d'une scène : `<scène>.preload.json`, `<scène>.preload.asset` (API-36, `preload_asset.hpp`)

Un fichier par scène, écrit par le programme de debug en jouant (préchargement appris, A118, A121) ou par un outil (éditeur de
scènes). Source : `assets/preload/<nom>.preload.json` ; version finale : `bin/release/assets/preload/<nom>.preload.asset`, compilé
par `orosmo-assets` (`buildAssets`, aussi `--preload-only`), lu sans analyser de JSON.

**Nom du fichier** (API-38, A124 ; `checkSceneName`, `preloadFileStem`, `sceneOfPreloadStem`) : le **nom lisible de la scène**,
tel quel (`level` → `level.preload.json`, `Niveau été` → `Niveau été.preload.json`, UTF-8). Un nom de scène doit donc être un nom
de fichier sûr sous Windows, Linux et macOS : UTF-8 valide, 1 à 200 octets ; ni `/ \ : * ? " < > | %`, ni caractère de contrôle ;
ni point ni espace au début ; ni point ni espace à la fin ; pas un nom réservé de Windows (CON, PRN, AUX, NUL, COM1 à COM9, LPT1 à
LPT9, COM¹ à COM³, LPT¹ à LPT³, CONIN$, CONOUT$, en toute casse, pour la partie avant le premier point). Deux scènes dont les noms ne
diffèrent que par la casse (`Menu`, `menu` ; `Été`, `été`) sont refusées (`checkSceneNames`) : un disque sans casse n'en ferait qu'un
fichier. Refus : au démarrage du jeu (`run`, `attach`), au rechargement de la bibliothèque du jeu, et par `orosmo-assets` (erreur
du fichier), avec ce qui ne va pas et quoi changer. Un fichier dont le nom n'est celui d'aucune scène : avertissement au démarrage
du debug et dans `--check-preload`.

**Anciens noms** (API-36 à API-37, `legacyPreloadFileStem`, `sceneOfLegacyPreloadStem`) : `a`-`z`, `0`-`9`, `-`, `_` gardés, tout
autre octet écrit `%XX`, noms réservés de Windows avec la première lettre en `%XX` (`Boss 2` → `%42oss%202`). Le programme de debug
les renomme une fois au nom de la scène (avertissement « commit the change » ; si le nouveau est déjà là, l'ancien reste) ; la
version finale lit l'ancien `.preload.asset` si le nouveau manque ; `orosmo-assets` compile un ancien source sous le nouveau nom
(avertissement) et retire l'ancien `.preload.asset`.

**Source JSON** (`version: 1`) : objet à clés `version` (obligatoire), `about` (texte, ignoré), `scene` (facultatif ; s'il est là,
le nom de la scène du fichier, sinon erreur), `start` et `desyncStart` (listes facultatives, dans l'ordre de chargement). Élément :
`{"kind": "model" | "object" | "group" | "texture" | "sound", "name": "<comme le code l'écrit>", "copies": <entier ≥ 1, défaut 1>}`.
Clé inconnue : erreur (une faute de frappe ne passe pas). Un élément listé deux fois : une fois, à sa première place, le plus grand
`copies` (dans les deux listes : dans `start`). Écrit par le moteur dans un ordre fixe, deux espaces d'indentation, une ligne par
élément, fin de ligne finale : mêmes données, mêmes octets. `start` est attendu avant `start()` de la scène ; `desyncStart` est lu en
arrière-plan, sans être attendu.

**Fichier compilé** : conteneur `.asset` ci-dessus, `kind` 3, `formatVersion` 1 (`kPreloadAssetVersion`), une section `PREL` :
nom de la scène (u32 taille, octets), u32 nombre d'éléments de `start`, u32 nombre de `desyncStart`, puis chaque élément : u8
genre (0 model, 1 object, 2 group, 3 texture, 4 sound), trois octets à zéro, u32 `copies`, u32 taille du nom, octets du nom. Lecture :
tout est vérifié (CRC, tailles, genre, `copies` ≥ 1, nom non vide, aucun octet de trop). Tests : `tests/assets/preload_asset_tests.cpp`.

**Ancien fichier** `assets/preload.learned.json` (API-33, un fichier pour toutes les scènes) : converti une fois par le programme de
debug (A121), refusé avec un avertissement par `orosmo-assets`.

## Éclairage précalculé : `.oglight`, « OGBL » v2 et v1 (M10 L7 et L7c-6, `baked_lighting.hpp`)

Un fichier par scène, écrit par la cuisson (`--bake-lighting`, `Application::bakeLighting`, `saveBakedLighting`) et lu sans capture
(`Scene::bakedLighting`, `Application::loadBakedLighting`, `loadBakedLighting`). Petit-boutiste. Le moteur **écrit la version 2**
et **lit les versions 1 et 2**.

**Version 2** (M10 L7c-6, A138) : conteneur à sections ci-dessus (`core/container.hpp` : CRC-32 de l'en-tête, de la table et de
chaque section, taille du fichier vérifiée), magic `OGBL` suivi de l'entier 2 sur 4 octets (là où la version 1 écrit sa version :
un lecteur de la version 1 répond `kVersionMismatch`, pas une erreur de lecture), `formatVersion` 2, `minReader` 2, `kind` 0.
Sections, dans cet ordre :

| Section | Nombre | Contenu |
| --- | --- | --- |
| `OGIV` | 0 à `kMaxGiVolumes` (8) | une grille de sondes par section, octets de `encodeIrradianceVolume` (« OGIV » v1, L6), dans l'ordre d'ajout des volumes (`BakedLighting::volume` puis `additionalVolumes`) ; M10 bis L12 : plusieurs, 32 768 sondes au plus en tout (L7 : 0 ou 1) |
| `OGIR` | 0 à `kMaxReflectionProbes` | une sonde de reflet par section, octets de `encodeReflectionProbe` (« OGIR » v1), dans l'ordre |
| `LMPG` | 0 à 255 (`kMaxLightmapPages`) | une page de lightmap par section, dans l'ordre : u32 côté de la page en texels, u32 format (1 = RGBA16F, le seul), puis côté² × 4 demi-flottants (ligne 0 = v nul) |
| `LMOB` | 0 ou 1 | u32 nombre d'objets, puis par objet : u32 page, 4 × f32 `scaleOffset` (UV de la page = UV2 × xy + zw, comme `unity_LightmapST`) |
| `SCNH` | 0 ou 1 | empreinte de la scène : u32 nombre d'objets, puis par objet 88 octets : u64 hachage FNV-1a de la géométrie (espace objet), u32 sommets, u32 index, 16 × f32 transformation (colonnes), f32 `lightmapScale`, u32 `resolution` |

`LMPG`, `LMOB` et `SCNH` vont ensemble (toutes ou aucune : `kParse` sinon) ; toutes les pages ont le même côté. `LMDR` (lightmaps
directionnelles) est un nom **réservé**, jamais écrit (A138). Lecture : une section inconnue est ignorée si elle porte
`kSectionOptional`, sinon `kUnsupported` (« bake the lighting again ») ; format de page inconnu : `kUnsupported` ; CRC faux, fichier
tronqué, tables incohérentes : `kParse` ; version plus récente : `kVersionMismatch`. Écriture **déterministe** : mêmes données, mêmes
octets (aucune date, aucun chemin ; vérifié par un test). Pas de compression (G1063). L'empreinte ne sert pas à refuser le fichier :
c'est `applyLightmaps` qui la compare à la scène chargée et, si elle diffère, n'utilise pas les lightmaps (avertissement, sondes
de L7 seules).
Plusieurs `OGIV` (M10 bis L12) : la structure du conteneur ne change pas (même version 2) ; un moteur d'avant L12 refuse un tel
fichier (`kParse`, « two irradiance volumes ») sans rien charger, un fichier à un seul volume reste lu par tous (G1177). Les
cascades qui suivent la caméra ne sont jamais écrites (G1174).

**Version 1** (M10 L7, toujours lue ; écrite seulement par `encodeBakedLightingV1`, pour les tests). En-tête de 16 octets : étiquette
`OGBL`, u32 version (1), u32 grille présente (0 ou 1), u32 nombre de sondes de reflet (au plus `kMaxReflectionProbes`). Puis la
grille (si présente) et chaque sonde de reflet, chacune en bloc : u64 taille, puis les octets du format de L6 (« OGIV » v1 pour la
grille : `encodeIrradianceVolume`, flottants 32 bits ; « OGIR » v1 pour une sonde de reflet : `encodeReflectionProbe`,
demi-flottants ; `probe_volume.hpp`). Lecture : tout est vérifié (étiquette, version : `kVersionMismatch`, blocs tronqués, octets
de trop, données de chaque bloc : `kParse`) ; écriture refusée pour des données vides ou incohérentes (`kInvalidArgument`). Un seul
volume (le premier, si `additionalVolumes` n'est pas vide). Pas de
compression ni d'empreinte de la scène, ni lightmaps. Tests : `tests/renderer/baked_lighting_tests.cpp` (cas « OGBL file… » et
« M10-L7c6 OGBL v2… ») ; plusieurs volumes : `tests/renderer/gi_grids_tests.cpp` (« M10bis-L12 OGBL v2 with several OGIV… »).

## Limites liées

G195 (PBR : un jeu d'UV, un adressage par texture, chemins instanciés hors PBR), G196 (pas de constantes de spécialisation),
G197 (sondes et environnement), G198 (animation), G199 (foules), G200 (KTX2, cuisson, rechargement) : voir `docs/GAPS.md`.
