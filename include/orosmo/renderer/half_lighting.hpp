// G1312 (M10 bis) : éclairage à demi-résolution (half-resolution lighting). Un plugin peut calculer une part lente à varier de
// l'éclairage (éclairage global, ombres) pour un pixel sur quatre, avant la passe de scène ; les matériaux l'agrandissent en suivant
// les surfaces, et refont le calcul entier là où aucun voisin n'est sur la même surface (bords d'objets, transparents). Éteint tant
// qu'aucun plugin ne le demande (`RenderFeature::halfLightingTiles`) : ni passe, ni texture, ni définition de shader.
//
// Une seule texture RGBA16F (liaison kHalfLightingBinding du groupe 0), en tuiles côte à côte de la moitié de la résolution de rendu
// (arrondie au-dessus) :
//   kHalfGuideTile  : repère, écrit par le renderer : normale (octaédrique, xy), profondeur linéaire (z), 1 où il y a une surface (w) ;
//   kHalfGiTile     : irradiance / π des sondes × poids (rgb), poids (a) (GiFeature) ;
//   kHalfShadowTile : visibilité de quatre lumières au plus (ShadowFeature) ;
//   kHalfAreaTile   : apport des lumières de surface sans ombre (rgb), écrit par le renderer (G1380, `SceneRenderer::setHalfAreaLights`,
//                     éteint par défaut ; passe « area.half », shaders/rhi/area_half.comp).
// Le texel (x, y) d'une tuile vaut pour le pixel (2x, 2y) de la scène. Lecture : shaders/rhi/half_lighting.glsl.
//
// La pré-passe de profondeur tourne alors toujours, écrit aussi l'AOV des normales, et la profondeur est échantillonnable.
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/bind_group_cache.hpp"
#include "orosmo/renderer/pipeline_cache.hpp"
#include "orosmo/renderer/render_graph.hpp"
#include "orosmo/renderer/shader_library.hpp"
#include "orosmo/rhi/device.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>

namespace orosmo::renderer
{

inline constexpr std::uint32_t kHalfLightingBinding = 13; // groupe 0
inline constexpr std::uint32_t kHalfGuideTile = 0;
inline constexpr std::uint32_t kHalfGiTile = 1;
inline constexpr std::uint32_t kHalfShadowTile = 2;
inline constexpr std::uint32_t kHalfAreaTile = 3;     // G1380 (OROSMO_HALF_AREA_TILE)
inline constexpr std::uint32_t kHalfShadowLights = 4; // voies de la tuile des ombres (OROSMO_SHADOW_HALF_LIGHTS)

inline constexpr const char *kHalfAreaPass = "area.half"; // passe qui remplit kHalfAreaTile

// G1315 : pixels sans assez de voisins sur leur surface (`SceneRenderer::setHalfLightingEdges`).
enum class HalfLightingEdges : std::uint8_t
{
    kExact, // calcul entier : contours et bords nets d'ombre comme sans demi-résolution
    kFast,  // jamais de calcul entier (il n'est plus dans le programme, plus court) : le voisin le plus ressemblant ; petites marches
            // sur les ombres fines
};
constexpr std::uint32_t halfTileBit(std::uint32_t tile) noexcept { return 1u << tile; }

// Côté d'une tuile pour une scène de `size` pixels.
rhi::Extent2D halfTileSize(rhi::Extent2D size) noexcept;
// Tuiles à réserver pour ce masque (repère compris) : la plus haute + 1 ; 0 si le masque est vide.
std::uint32_t halfTileCount(std::uint32_t tiles) noexcept;

// Donné aux plugins par `RenderFeature::declareHalfLighting`, après la pré-passe et avant la scène.
struct HalfLightingTargets
{
    RgTexture target;           // à écrire en image de stockage, dans sa tuile
    RgTexture depth;            // profondeur de la pré-passe (D32, reverse-Z)
    RgTexture normals;          // AOV des normales de la pré-passe (x < 0 : pas de géométrie)
    rhi::SamplerHandle sampler; // au plus proche, pour `depth` et `normals` (lus par texelFetch)
    rhi::Extent2D tileSize{};
};

// Constantes poussées des shaders qui remplissent une tuile (half_common.glsl).
struct HalfLightingPush
{
    std::uint32_t tileWidth = 0;
    std::uint32_t tileHeight = 0;
    std::uint32_t offsetX = 0; // première colonne de la tuile
    std::uint32_t pad = 0;
};
HalfLightingPush halfLightingPush(rhi::Extent2D tileSize, std::uint32_t tile) noexcept;
inline constexpr std::uint32_t kHalfWorkgroup = 8; // local_size des shaders des tuiles

// Texture et passe du repère, tenues par SceneRenderer.
class HalfLighting
{
  public:
    HalfLighting() = default;
    ~HalfLighting();
    HalfLighting(const HalfLighting &) = delete;
    HalfLighting &operator=(const HalfLighting &) = delete;

    // Texture à la bonne taille pour ces tuiles, programme du repère : rien si déjà faits. `clustered` : la tuile des lumières de surface
    // suit la liste du cluster de chaque pixel (forward+, G1423) au lieu de toutes les parcourir.
    core::Result<> ensure(rhi::Device &device, ShaderLibrary &library, const std::filesystem::path &shaderDirectory,
                          rhi::Extent2D renderSize, std::uint32_t tiles, bool clustered = false);
    // Importe la texture et déclare la passe « half.guide » (elle lit le groupe 0 de l'image : FrameData).
    core::Result<HalfLightingTargets> declareGuide(RenderGraph &graph, PipelineCache &pipelines, RgTexture depth, RgTexture normals);
    // G1380 : passe « area.half », qui remplit kHalfAreaTile (elle lit le groupe 0 de l'image : caméra, lumières, FrameData) ; `ensure` a
    // reçu le bit de cette tuile.
    core::Result<> declareArea(RenderGraph &graph, PipelineCache &pipelines, const HalfLightingTargets &targets);

    rhi::TextureHandle texture() const noexcept { return texture_; }
    rhi::SamplerHandle sampler() const noexcept { return sampler_; }
    rhi::Extent2D tileSize() const noexcept { return tileSize_; }
    std::uint32_t tileCount() const noexcept { return tileCount_; }
    // Groupes de l'image, à la fin de l'image.
    void frameEnded() noexcept;

  private:
    // Passe de calcul `name` : `program` remplit la tuile `tile` depuis la profondeur et les normales de la pré-passe.
    void declareTile(RenderGraph &graph, PipelineCache &pipelines, const HalfLightingTargets &targets, const char *name,
                     ShaderProgram &program, std::uint32_t tile);

    rhi::Device *device_ = nullptr;
    rhi::TextureHandle texture_;
    rhi::SamplerHandle sampler_; // au plus proche
    rhi::Extent2D tileSize_{};
    std::uint32_t tileCount_ = 0;
    std::shared_ptr<ShaderProgram> guide_;
    std::shared_ptr<ShaderProgram> area_; // G1380 : chargé à la première demande de sa tuile
    bool areaClustered_ = false;          // `area_` est la variante du forward+
    BindGroupCache groups_;
};

} // namespace orosmo::renderer
