// M10 L7c-6 (REN-16, A138) : rendu des lightmaps cuites, en plugin du graphe de passes (RenderFeature « lightmap », règle 14).
// Les données viennent de `bakeLightmaps` ou d'un fichier OGBL v2 (`BakedLighting::lightmaps`, baked_lighting.hpp).
//
// Sur le GPU : un tableau de textures RGBA16F (`sampler2DArray`, une couche par page, sans mipmaps, filtre bilinéaire, bord
// « clamp to edge »), lié au groupe 0 de l'image, liaison `kLightmapBinding` (11 : décision A138, groupe 0 et tableau de pages).
// Les programmes des dessins qui portent une lightmap sont compilés avec `OROSMO_LIGHTMAP` (`lightmapShaderDefines`,
// shaders/rhi/lightmap.glsl) : ils lisent l'UV2 (second flux de sommets, emplacement 11) placée dans la page par le bloc du modèle
// (`Mesh::setLightmap` : page et `scaleOffset`, 16 octets de plus dans `ModelBlock`).
//
// Qui lit quoi (jamais les deux sur un même pixel) :
//   - un dessin avec lightmap (objet statique : `Mesh::setLightmap`, maillage avec UV2) lit la lightmap, qui remplace l'ambiante,
//     la grille de L7 et le diffus de l'IBL ;
//   - un dessin sans lightmap (objet dynamique, objet sans UV2, instances) garde son programme d'avant et lit la grille de L7.
// Lumières : le direct d'une lumière Baked est dans la lightmap (elle est éteinte en temps réel une fois les données chargées :
// `BakedLightingState::kLoaded`) ; une lumière Mixed n'y a que ses rebonds, son direct et son ombre restent en temps réel ; une
// lumière Realtime n'y est pas.
//
// Sans données (rien de chargé, `clear`, désactivé) : aucune liaison, aucune définition, aucun programme de plus : l'image est
// celle d'avant, au pixel près.
//
// Repli (`applyLightmaps`) : des lightmaps cuites pour une autre scène (empreinte « SCNH » différente) ne sont pas chargées : un
// avertissement (une fois par plugin), les objets lisent les sondes de L7 comme les objets dynamiques, jamais une image fausse.
//
// Limites : pas de lightmap pour les dessins instanciés, les foules, le GPU-driven, les transparents de `TransparentFeature` ni
// les captures des sondes (docs/GAPS.md, G1060 à G1069).
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/light.hpp"
#include "orosmo/renderer/lightmap.hpp"
#include "orosmo/renderer/mesh.hpp"
#include "orosmo/renderer/render_context.hpp"
#include "orosmo/renderer/render_feature.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace orosmo::renderer
{

inline constexpr std::uint32_t kLightmapBinding = 11; // groupe 0 : tableau des pages (shaders/rhi/lightmap.glsl)

class LightmapFeature final : public RenderFeature
{
  public:
    static constexpr const char *kName = "lightmap";

    static core::Result<std::unique_ptr<LightmapFeature>> create(rhi::Device &device);
    static core::Result<std::unique_ptr<LightmapFeature>> create(const RenderContext &context) { return create(context.device()); }
    const rhi::Capabilities &capabilities() const noexcept { return device_.capabilities(); } // règle 11 (`lightmapPagesFit`)
    ~LightmapFeature() override;
    LightmapFeature(const LightmapFeature &) = delete;
    LightmapFeature &operator=(const LightmapFeature &) = delete;

    std::string name() const override { return kName; }
    bool leavesSceneColor() const noexcept override { return true; }
    std::vector<Define> lightmapShaderDefines() const override;
    core::Result<> declarePasses(RenderGraphBuilder &builder) override;
    std::optional<std::uint64_t> passSignature() const override;

    // Envoie les pages au GPU (remplace les précédentes) et garde la place de chaque objet. kInvalidArgument : données
    // incohérentes (`LightmapData::consistent`) ; kUnsupported : pages trop grandes pour ce GPU (`lightmapPagesFit`) ; erreurs du
    // périphérique. En cas d'erreur, les données d'avant sont gardées.
    core::Result<> setData(const LightmapData &data);
    // Retire les lightmaps : plus aucun dessin ne les lit (les `Mesh::setLightmap` restent, sans effet).
    void clear() noexcept;
    bool hasData() const noexcept { return !texture_.isNull(); }
    // Désactivé : comme sans données (les pages restent sur le GPU).
    void setEnabled(bool enabled) noexcept { enabled_ = enabled; }
    bool enabled() const noexcept { return enabled_; }
    // Vrai si des dessins peuvent lire les lightmaps à la prochaine image.
    bool active() const noexcept { return enabled_ && hasData(); }

    std::uint32_t pageSize() const noexcept { return pageSize_; }
    std::uint32_t pageCount() const noexcept { return pageCount_; }
    // Place de chaque objet cuit, dans l'ordre de la cuisson (vide sans données).
    std::span<const LightmapObject> objects() const noexcept { return objects_; }
    // Règle la lightmap de `mesh` sur celle de l'objet `object` (`Mesh::setLightmap`) ; sans données, objet hors bornes ou maillage
    // sans UV2 : `Mesh::clearLightmap` et faux.
    bool assign(Mesh &mesh, std::uint32_t object) const noexcept;
    rhi::TextureHandle texture() const noexcept { return texture_; }

    // Repli : avertit une seule fois par plugin que les lightmaps ne correspondent pas à la scène (`applyLightmaps`).
    void warnMismatch(const std::string &why);
    bool mismatchWarned() const noexcept { return mismatchWarned_; }

  private:
    explicit LightmapFeature(rhi::Device &device) noexcept : device_(device) {}

    rhi::Device &device_;
    rhi::TextureHandle texture_; // tableau 2D RGBA16F, une couche par page
    rhi::SamplerHandle sampler_;
    std::uint32_t pageSize_ = 0;
    std::uint32_t pageCount_ = 0;
    std::vector<LightmapObject> objects_;
    bool enabled_ = true;
    bool mismatchWarned_ = false;
};

// Définitions des programmes qui lisent une lightmap (OROSMO_LIGHTMAP) ; données par `LightmapFeature::lightmapShaderDefines`.
// Règle 11 : vrai si les pages tiennent dans les limites du périphérique (`pageSize` ≤ `Capabilities::maxTextureSize`). Le nombre de
// couches (au plus `kMaxLightmapPages`, 255) est sous le minimum garanti par tous les backends (Vulkan 256, OpenGL 4.3 et Metal 2048).
bool lightmapPagesFit(const LightmapData &data, const rhi::Capabilities &caps) noexcept;
std::vector<Define> lightmapDefines();

// Chargement des lightmaps d'une scène : si l'empreinte de `data` est celle de `scene` (`lightmapFingerprintMismatch`), les pages
// sont envoyées (`LightmapFeature::setData`), `lights` (facultatif) passe en `BakedLightingState::kLoaded` (les lumières Baked
// n'éclairent plus en temps réel : leur direct est dans les lightmaps) et le résultat est vrai. Sinon : repli, les lightmaps du
// plugin sont retirées, un avertissement est journalisé (une fois par plugin), `lights` n'est pas touché et le résultat est faux :
// l'appelant garde les sondes de L7 (`applyBakedLighting`, qui règle lui-même `lights`) ou l'éclairage en temps réel. Même repli
// (avertissement compris) si les pages dépassent les limites du GPU (`lightmapPagesFit`, règle 11).
// kInvalidArgument : données incohérentes ; erreurs du périphérique.
core::Result<bool> applyLightmaps(LightmapFeature &feature, LightManager *lights, const LightmapData &data,
                                  const LightmapSceneFingerprint &scene, float tolerance = 1e-4f);

} // namespace orosmo::renderer
