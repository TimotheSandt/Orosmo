# assets

Couche 4 de `docs/03` §1 : import et préparation des contenus (images, glTF, cuisson, rechargement). Archive : `libassets.a`
(`src/assets/`), API publique `include/orosmo/assets/`. Dépend de `renderer`, `rhi`, `platform` et `core`. Namespace
`orosmo::assets`. Créé en M6 (lots A et B, `docs/05`, A70). Bibliothèques : stb (images), libktx (KTX2), meshoptimizer (cuisson), cgltf (glTF, implémentation dans `src/ThirdParty/Cgltf.cpp`).

| En-tête | Rôle |
| --- | --- |
| `image_loader.hpp` | `decodeImage` (octets en mémoire) et `loadImage` (fichier) : PNG, JPG, TGA, BMP décodés par stb en RGBA8, première ligne = haut (A26) ; `TextureRole` (`kColor`, `kData`, `kNormal`) → `colorSpaceOf`, `textureFormatFor` (couleur en `kRGBA8Srgb`, données en `kRGBA8Unorm`) |
| `ktx2.hpp` | `decodeKtx2` / `loadKtx2` (KTX2 : Basis Universal transcodé vers BC7, ASTC 4x4 ou RGBA8 selon `Capabilities`), `encodeKtx2` (UASTC + zstd, déterministe), `buildMipChain` ; `TextureCache` les charge directement et `reloadChanged` recharge les fichiers modifiés (ASSET-03, ASSET-05) |
| `model.hpp` | `Model` : données CPU d'un glTF 2.0 (maillages et primitives avec positions, normales, tangentes, UV 0 et 1, couleurs, articulations et poids ; matériaux métal/rugosité avec modes alpha, double face, `KHR_materials_unlit`, `KHR_materials_emissive_strength` ; textures, échantillonneurs, images incluses ou externes ; nœuds TRS ; caméras ; lumières `KHR_lights_punctual` ; peaux ; animations ; scènes), `worldMatrices`, `stats`, `validate` ; `loadGltf` / `parseGltf` (cgltf : `.gltf`, `.glb`, data URI ; bandes et éventails convertis en listes ; matrices de nœud décomposées en TRS) ; `saveGltf` (`.glb` ou `.gltf` + `.bin`) |
| `model_loader.hpp` | `ModelLoader` (M8-L12a, A75.2) : possède `TextureCache`, `renderer::PbrShaderCache` et `PbrDefaults` ; `create(context)`, `load(path)` (erreur qui nomme le fichier), `createRenderModel(model, options)`, `reloadChanged` |
| `render_model.hpp` | `RenderModel` : un `Model` prêt à dessiner (une `renderer::Mesh` aux sommets PBR par primitive, un `PbrMaterial` par matériau, plus le matériau par défaut de glTF ; un dessin par nœud et primitive de la scène ; `setRootTransform`, `setNodeMatrices`, `draw`) ; `pbrMaterialDesc`, `pbrVertices` (normales et tangentes calculées si absentes), `blendModeForAlpha` |
| `texture_cache.hpp` | `createTexture` (image décodée → `renderer::Texture` au format de l'usage, mips générés sur le GPU) ; `TextureCache` : une texture partagée par (chemin normalisé, usage, filtre, adressage), `loadFromMemory` pour les images incluses dans un fichier, `purgeUnused`. **API-27** : `decodeTexture` (sans GPU, sûr depuis n'importe quel fil : PNG/JPG en RGBA8, KTX2 transcodé), `TextureCache::provide` / `provideEncoded` / `encodedKey` / `withdrawProvided` / `providedUsed` (une image décodée d'avance est prise par `load` ou `loadFromMemory` sans lire ni décoder) ; le premier transcodage Basis de libktx se fait seul (son initialisation n'est pas protégée) |
| `bake.hpp` | Cuisson de maillages (ASSET-04) : `bakePrimitive` (dédoublonnage, cache de sommets, surdessin, ordre mémoire, quantification normales/tangentes snorm16 et UV half, LOD par simplification), `unbake`, conteneur `.omesh` (`writeBakedMesh`, `readBakedMesh`, bornes vérifiées) ; les textures se cuisent avec `encodeKtx2` |
| `object_desc.hpp` | API-19 : fichiers d'objet (`*.object.json`) et de groupe (`*.group.json`) : `ObjectDesc` / `GroupDesc` (champs facultatifs), `parseObject` / `parseGroup` (version de schéma, erreur avec le chemin du champ), `mergeObjectDesc` / `resolveObject` (priorité par champ feuille objet > groupe > moteur, tableaux remplacés), `resolveGroup` (groupes imbriqués, cycles et profondeur refusés), `entryWorldTransform` / `placeEntry` (emplacement du groupe : le code l'emporte sur le JSON) |
| `object_asset.hpp` | API-20 : `.asset` compilés (un suffixe, octet `kind` : objet ou groupe) : `compileObject`, `compileGroup`, `loadObject`, `loadGroup`, `readGroupIndex`, `assetKind`, et `loadObjectSource` / `loadGroupSource` (développement, sans compiler) ; `applyMaterialOverride` (texture de remplacement ou de secours, teinte) |
| `object_open.hpp` | API-22 : un objet ou un groupe par son nom logique (`props/arbre`), depuis les JSON (`AssetFiles::kSources`) ou les `.asset` (`kCompiled`) : `assetStem`, `openObject`, `openGroup` (entrées avec ce que l'objet définit lui-même, `ShadowParams own`, et les `defaults` du groupe) ; erreurs qui nomment le fichier et le dossier. Utilisé par `oro::Scene::object` / `loadGroup` |
| `asset_build.hpp` | API-21 : `buildAssets` (parcourt un dossier d'assets, sortie en miroir) ; l'outil `tools/assets/orosmo_assets.cpp` n'en est qu'une enveloppe. **API-36** : compile aussi `preload/<scène>.preload.json` en `.preload.asset`, retire ceux d'une scène disparue (`BuildReport::removed`), `BuildOptions::preloadOnly` ; l'ancien `preload.learned.json` n'est plus copié (avertissement). **API-38** : un nom de fichier refusé (`checkSceneName`) ou deux fichiers égaux à la casse près sont des erreurs ; un ancien nom `%XX` est compilé sous le nouveau nom (avertissement) |
| `preload_asset.hpp` | **API-36** : le préchargement d'une scène, un fichier par scène (`ScenePreload` : parties `start` et `desyncStart`, `PreloadEntry` : genre, nom, copies) ; nom de fichier = nom lisible de la scène (**API-38** : `checkSceneName` / `checkSceneNames` refusent un nom qui n'est pas un nom de fichier sûr partout et deux noms égaux à la casse près, `sceneNameKey`, `preloadFileStem`, `sceneOfPreloadStem` ; anciens noms `%XX` : `legacyPreloadFileStem`, `sceneOfLegacyPreloadStem` ; chemins UTF-8 : `utf8Path`, `utf8Name`) ; source JSON (`writePreloadSource`, `parsePreloadSource`) ; `.asset` `kind` 3, section `PREL` binaire (`compilePreload`, `loadPreload`). Écrit par la couche simple (préchargement appris, `oro::Game`) ou par un outil ; format dans `docs/FORMATS.md` |

Exemple :

```cpp
orosmo::assets::TextureCache textures(device);
auto albedo = textures.load("res/brick.png");                                      // sRGB, mips
auto normal = textures.load("res/brick_n.png", {orosmo::assets::TextureRole::kNormal}); // linéaire
```

Mips : générés par le backend (`CommandEncoder::generateMips`) ; une texture sRGB est filtrée dans l'espace linéaire (vérifié sur
OpenGL et Vulkan : `tests/assets/texture_loading_tests.cpp`, damier noir et blanc → mip 188 en sRGB, 128 en linéaire).

Formats pris en charge et limites, en un seul endroit : `docs/FORMATS.md`. Démo : `--scene anim` (personnage glTF généré, importé,
skinné et animé, foule de 1000 agents, texture rechargée à chaud).

Limites de l'import glTF : pas de cibles de forme (morph targets, ANIM-05), pas de Draco ni de meshopt (refusés en `kUnsupported` quand ils sont requis), `KHR_texture_transform` ignoré, au plus 4 influences d'os par sommet (`JOINTS_1` ignoré avec un avertissement), primitives de points et de lignes ignorées avec un avertissement. Les images externes ne sont pas lues à l'import (chemin absolu dans `ImageData::path`).

Limites du rendu (`RenderModel`) : un seul jeu d'UV (une carte qui demande `TEXCOORD_1` est lue avec `TEXCOORD_0`, avec un avertissement) ; un seul mode d'adressage par texture (celui de `wrapS`) ; tangentes calculées par triangle (pas MikkTSpace) ; un nœud à échelle négative inverse le sens des faces (la face avant devient arrière) ; les primitives transparentes (`BLEND`) sont dessinées dans l'ordre du fichier, sans tri.

Limites des textures : images 8 bits par canal seulement (les PNG 16 bits sont réduits à 8 bits par stb) ; pas de HDR ici (IBL, lot D) ; KTX2 2D seulement (`ktx2.hpp`, G200).

Limites de la cuisson : les LOD sont guidés par les positions seules (coutures d'UV ou de normales non protégées) et partagent les sommets du LOD 0 ; pas de cibles de forme.

Objets et groupes en fichiers (API-19 à 21) : guide `site/src/content/docs/guides/contenus/objets-et-groupes.md`, format dans `docs/FORMATS.md`. Dépendances du module inchangées : `object_*` et `asset_build` n'utilisent que `core`, `model`, `bake`, `ktx2` et `image_loader` (aucun appel graphique). Limites : G650 à G654.
