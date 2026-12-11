// M10 L7c-3 et L7c-4 (REN-16, A138) : traceur de rayons sur CPU pour la cuisson des lightmaps : lumière directe (L7c-3) et
// lumière indirecte à plusieurs rebonds (L7c-4) en des points de surface.
//
// Méthode (A138, choix c) : path tracing sur CPU, multithreadé, déterministe. L7c-3 pose la scène (`LightmapScene`), le traceur
// (`LightmapTracer`, implémentation `CpuLightmapTracer`, sur la BVH de triangle_bvh.hpp) et la lumière directe (`lightmapDirect`) ;
// L7c-4 ajoute les rebonds, les matériaux, l'émission et les texels invalides (`lightmapIndirect`) ; le débruitage (L7c-5) et les
// textures (L7c-2, L7c-6) viennent ensuite. Aucun appel au GPU.
//
// Interface (règle 14) : `LightmapTracer::bake` prend des données simples (scène, points, réglages) et rend un tampon de radiance par
// point ; un traceur GPU (EXT-03) la réalise à son tour, parcourt la même BVH (disposition plate) et tire les mêmes nombres
// (`lightmapRandom`, hachage sans état) : il peut se comparer au CPU point par point.
//
// Lumière directe : valeur = irradiance / π dans la convention des lumières du moteur (comme les SH de L6 et `addDirectLight` : une
// surface face à une lumière d'intensité I reçoit I ; diffus = albédo × valeur). Next event estimation (NEE) pour chaque lumière :
//   - ponctuelle et projecteur : atténuation fenêtrée du moteur (`lightAttenuation`, `lightRange`), cône linéaire de `spotCone`,
//     n·l ; ombre nette (un rayon) ou douce si `sourceRadius` > 0 (disque de ce rayon face au point) ;
//   - directionnelle : couleur × intensité × n·l ; pénombre par le diamètre apparent `sourceAngle` (degrés, comme L4) ;
//   - rectangle et disque : facteur de forme exact du polygone coupé à l'horizon (même valeur que le diffus LTC du temps réel ; un
//     disque est le polygone de kDiskLightSides côtés de même aire) × fenêtre de portée ; pénombre par échantillonnage de la surface ;
//   - ciel (`LightmapSky` et lumières ambiantes) : ambiante + environnement en SH (irradiance / π de l'IBL), occulté par des rayons
//     tirés selon le cosinus.
// L'ombre est un rapport (« ratio estimator », Heitz et al. 2018) : valeur sans ombre exacte × (Σ poids des échantillons visibles /
// Σ poids). Hors pénombre, le résultat est exact et sans bruit ; en pénombre, l'écart tend vers 0 avec le nombre d'échantillons.
// L'origine des rayons est décalée de quelques ulps le long de la normale (contre l'acné, Wächter et Binder 2019).
//
// Lumière indirecte (L7c-4) : path tracing de `indirectSamples` chemins par point, `bounces` rebonds au plus. Chaque segment part
// selon le cosinus (premier segment stratifié) ; à chaque impact sur une face avant (ou une face d'un matériau `doubleSided`) :
//   - l'émission du matériau (radiance, comme les objets `setGlow` ; voir glow_light.hpp) s'ajoute ;
//   - l'albédo (constant × texture) multiplie le poids du chemin, puis next event estimation (NEE) de chaque lumière de la scène,
//     un échantillon par lumière, avec les fonctions du direct ;
//   - roulette russe (« Russian roulette ») à partir du 2e rebond, tirée elle aussi par le hachage : survie = max(poids).
// Le dernier segment (après `bounces` rebonds) ne ramasse que l'émission et le ciel. Un segment qui s'échappe ramasse le ciel,
// sauf le premier (le ciel du point est déjà dans le direct). Un impact sur une face arrière d'un matériau simple face arrête le
// chemin (la lumière ne traverse pas). Chaque source est vue par une seule stratégie (lumières : NEE ; émission et ciel des
// rebonds : les segments), donc ni double compte ni MIS. N rebonds dans une boîte fermée d'albédo ρ qui émet Le donnent
// Le (1 + ρ + … + ρᴺ) (test du four blanc, « white furnace »). `bounces` = 0 : aucun rayon indirect, exactement le direct de
// L7c-3 (l'émission des matériaux ne compte qu'avec au moins un rebond, comme la lumière indirecte d'Unity).
//
// Texels invalides (« Backface Tolerance » d'Unity) : parmi les premiers segments qui touchent une surface, si la part de faces
// avant (ou de faces `doubleSided`) est sous `backfaceTolerance`, le point voit surtout l'intérieur d'un objet : il est marqué
// invalide (0 dans le masque `validity` de `bake`, 1 sinon ; un point de normale nulle ou non finie aussi). Sa radiance reste
// celle calculée ; la dilatation (L7c-5) la remplace. Ces rayons sont tirés même avec `bounces` = 0 (masque identique).
//
// Déterminisme (règle 9) : nombres aléatoires hachés sur (graine, point, rebond, échantillon, dimension), sans état ; chaque point
// écrit sa case, aucune somme partagée entre threads ; aucune fonction transcendante de la libm (polynômes et sqrt seulement, `-ffp-contract=off`) : mêmes octets
// avec 1 ou N threads, et entre plateformes (sommes de contrôle figées du direct et des rebonds dans
// tests/renderer/lightmap_tracer_tests.cpp).
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/light.hpp"
#include "orosmo/renderer/lightmap_settings.hpp"
#include "orosmo/renderer/triangle_bvh.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace orosmo::core
{
class TaskSystem;
}

namespace orosmo::renderer
{

inline constexpr std::uint32_t kLightmapNoTexture = 0xFFFFFFFFu;

// Triangle en espace monde. `object` : objet d'origine (lightmap de destination, L7c-2 ; rendu par la BVH) ; `material` : index
// dans `LightmapScene::materials` (hors du tableau : `LightmapMaterial{}`) ; `uvs` : coordonnées de la texture d'albédo
// (TEXCOORD_0) à chaque sommet. Face avant : sommets dans le sens trigonométrique, normale (p1 - p0) × (p2 - p0) (glTF).
struct LightmapTriangle
{
    std::array<glm::vec3, 3> positions{};
    std::uint32_t object = 0;
    std::uint32_t material = 0;
    std::array<glm::vec2, 3> uvs{};
};

// Matériau vu par les rebonds (L7c-4), noms de glTF : albédo diffus `baseColor` (linéaire) multiplié par la texture
// `baseColorTexture` (index dans `LightmapScene::textures`, kLightmapNoTexture : aucune) ; `emission` : radiance émise (couleur ×
// force de la lueur, comme `Mesh::setGlow` et le facteur émissif × force de glTF) ; `doubleSided` : les deux faces renvoient et
// émettent la lumière et aucune ne rend un texel invalide ; sinon la face arrière arrête les chemins.
struct LightmapMaterial
{
    glm::vec3 baseColor{0.8f};
    glm::vec3 emission{0.0f};
    std::uint32_t baseColorTexture = kLightmapNoTexture;
    bool doubleSided = false;
};

// Texture d'albédo décodée en RGB linéaire (sRGB déjà converti par l'appelant), lignes de haut en bas (u, v) = (0, 0) au coin
// haut gauche comme glTF ; filtre bilinéaire, répétition. Vide (largeur ou hauteur nulle, ou pas assez de texels) : blanc.
struct LightmapTexture
{
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<glm::vec3> texels;
};

// Lumière cuite : une `Light` du moteur (directionnelle, ponctuelle, projecteur, rectangle, disque ; une ambiante s'ajoute au ciel)
// et la taille de sa source pour la pénombre, mêmes noms et même règle que `LightShadowParams` (L4) : `sourceRadius` (m) pour une
// ponctuelle ou un projecteur, `sourceAngle` (diamètre apparent, degrés, au plus 90) pour une directionnelle ; négatif : défaut de
// L4 (kDefaultSourceRadius, kDefaultSourceAngleDegrees) ; 0 : ombre nette. Une lumière de surface prend sa vraie forme.
struct LightmapLight
{
    Light light{};
    float sourceRadius = -1.0f;
    float sourceAngle = -1.0f;
};

// Ciel : radiance uniforme `ambient` plus l'environnement `environment` (coefficients SH de l'irradiance / π, ceux de
// `ShIrradiance`, déjà multipliés par l'intensité diffuse de l'IBL ; tout à 0 : pas d'environnement).
struct LightmapSky
{
    glm::vec3 ambient{0.0f};
    std::array<glm::vec3, 9> environment{};
};

struct LightmapScene
{
    std::vector<LightmapTriangle> triangles;
    std::vector<LightmapMaterial> materials;
    std::vector<LightmapTexture> textures;
    std::vector<LightmapLight> lights;
    LightmapSky sky;
};

// Point de surface à éclairer : position monde et normale (unitaire, du côté qui reçoit la lumière). Un texel de lightmap (L7c-2).
struct LightmapSurfacePoint
{
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
};

// Sorties de `LightmapTracer::bake`, une case par point. `radiance` est obligatoire ; les autres sont facultatives (vides : pas
// écrites). `indirect` et `indirectVariance` servent au débruitage (L7c-5, lightmap_denoise.hpp), qui ne filtre que l'indirect.
struct LightmapBakeTargets
{
    std::span<glm::vec3> radiance{};       // irradiance / π totale : direct + indirect
    std::span<std::uint8_t> validity{};    // 1 point valide, 0 invalide (« Backface Tolerance »)
    std::span<glm::vec3> indirect{};       // part indirecte seule (0 si `bounces` = 0) ; radiance = direct + indirect
    std::span<float> indirectVariance{};   // variance de la luminance de `indirect` (variance de la moyenne des chemins)
};

// Traceur de la cuisson (règle 14), en données simples : la scène (géométrie, matériaux, lumières, ciel), les points, les réglages
// en entrée ; la radiance de chaque point en sortie. Aucun type propre au CPU : un traceur GPU (EXT-03) ou l'addon de ray tracing
// de l'auteur le réalise à son tour et se compare point par point à `CpuLightmapTracer` (même hachage aléatoire, même BVH).
class LightmapTracer
{
  public:
    LightmapTracer() = default;
    LightmapTracer(const LightmapTracer &) = default;
    LightmapTracer &operator=(const LightmapTracer &) = default;
    LightmapTracer(LightmapTracer &&) noexcept = default;
    LightmapTracer &operator=(LightmapTracer &&) noexcept = default;
    virtual ~LightmapTracer() = default;

    // Écrit dans `targets.radiance[i]` l'irradiance / π (RGB) au point `points[i]` : lumière directe et ciel (L7c-3), plus la
    // lumière indirecte de `bounces` rebonds (L7c-4) ; dans `validity[i]` 1 pour un point valide, 0 pour un point invalide (voir
    // « Texels invalides » plus haut) ; dans `indirect[i]` et `indirectVariance[i]` la part indirecte et la variance de sa
    // luminance (L7c-5). kInvalidArgument : une sortie non vide d'une autre taille que `points` (`radiance` vide comprise),
    // réglages hors bornes (`LightmapSettings::validate`), sommet non fini.
    virtual core::Result<> bake(const LightmapScene &scene, std::span<const LightmapSurfacePoint> points, const LightmapSettings &settings,
                                const LightmapBakeTargets &targets) = 0;

    // Radiance et masque des texels invalides (vide : pas écrit).
    core::Result<> bake(const LightmapScene &scene, std::span<const LightmapSurfacePoint> points, const LightmapSettings &settings,
                        std::span<glm::vec3> radiance, std::span<std::uint8_t> validity)
    {
        return bake(scene, points, settings, LightmapBakeTargets{.radiance = radiance, .validity = validity});
    }

    // Sans le masque des texels invalides.
    core::Result<> bake(const LightmapScene &scene, std::span<const LightmapSurfacePoint> points, const LightmapSettings &settings,
                        std::span<glm::vec3> radiance)
    {
        return bake(scene, points, settings, radiance, {});
    }
};

// Traceur CPU : BVH de `TriangleBvh` construite à chaque `bake`, points répartis sur `tasks` (nul : thread appelant). Chaque point
// écrit sa case, aucune somme partagée : mêmes octets quel que soit le nombre de threads.
class CpuLightmapTracer final : public LightmapTracer
{
  public:
    explicit CpuLightmapTracer(core::TaskSystem *tasks = nullptr) noexcept : tasks_(tasks) {}

    using LightmapTracer::bake;
    core::Result<> bake(const LightmapScene &scene, std::span<const LightmapSurfacePoint> points, const LightmapSettings &settings,
                        const LightmapBakeTargets &targets) override;

  private:
    core::TaskSystem *tasks_ = nullptr;
};

// ── Briques du traceur CPU (référence d'un traceur GPU, reprises par L7c-4) ──

// Triangles de la scène pour la BVH : `object` du triangle, primitive = index dans `scene.triangles`, masque plein.
std::vector<BvhTriangle> lightmapBvhTriangles(const LightmapScene &scene);

// Nombre aléatoire sans état dans [0, 1) (24 bits), haché sur (graine, point, rebond, échantillon, dimension) par PCG hash
// (Jarzynski et Olano, « Hash Functions for GPU Rendering », 2020), entiers de 32 bits seulement : le même hachage en GLSL refait
// exactement les mêmes échantillons. Dimensions du direct (rebond 0) : 2 k et 2 k + 1 pour la lumière k de `scene.lights`, puis
// 2 n et 2 n + 1 pour le ciel (n lumières). Indirect (L7c-4), rebond b ≥ 1, échantillon = index du chemin : 0 et 1 pour la
// direction du segment b, 2 pour la roulette russe au b-ième impact, 3 + 2 k et 4 + 2 k pour la NEE de la lumière k.
// Formule : h = pcg(pcg(pcg(pcg(pcg(pcg(dimension) ^ sample) ^ bounce) ^ point) ^ graine basse) ^ graine haute), résultat
// (h >> 8) × 2⁻²⁴.
float lightmapRandom(std::uint64_t seed, std::uint32_t point, std::uint32_t bounce, std::uint32_t sample, std::uint32_t dimension) noexcept;

// Origine d'un rayon qui part de la surface `position` du côté de `normal` (unitaire) : quelques ulps plus loin (anti-acné).
glm::vec3 lightmapOffsetOrigin(const glm::vec3 &position, const glm::vec3 &normal) noexcept;

// Lumière directe (irradiance / π, RGB) au point d'index `pointIndex` : toutes les lumières et le ciel occulté, `directSamples`
// échantillons par lumière étendue et `environmentSamples` pour le ciel. Normale nulle ou non finie : 0.
glm::vec3 lightmapDirect(const LightmapScene &scene, const TriangleBvh &bvh, const LightmapSurfacePoint &point, std::uint32_t pointIndex,
                         const LightmapSettings &settings) noexcept;

// Lumière indirecte (L7c-4) au point d'index `pointIndex` : `radiance` (irradiance / π, RGB, `bounces` rebonds, 0 si `bounces` = 0)
// et validité du point (`backfaceTolerance`). Le total d'un texel est `lightmapDirect` + `radiance` (seul le direct si
// `bounces` = 0). `variance` (L7c-5) : variance de la luminance (Rec. 709) de `radiance`, c'est-à-dire de la moyenne des
// `indirectSamples` chemins : (Σ l² - (Σ l)² / N) / (N (N - 1)) ; un seul chemin : l² ; 0 si `bounces` = 0. Elle règle le poids
// de luminance du débruitage (lightmap_denoise.hpp).
struct LightmapIndirect
{
    glm::vec3 radiance{0.0f};
    bool valid = true;
    float variance = 0.0f;
};
LightmapIndirect lightmapIndirect(const LightmapScene &scene, const TriangleBvh &bvh, const LightmapSurfacePoint &point,
                                  std::uint32_t pointIndex, const LightmapSettings &settings) noexcept;

// Albédo diffus d'un triangle (index dans `scene.triangles`) aux barycentriques (u, v) de `BvhHit` : `baseColor` × texture.
glm::vec3 lightmapAlbedo(const LightmapScene &scene, std::uint32_t triangle, float u, float v) noexcept;

} // namespace orosmo::renderer
