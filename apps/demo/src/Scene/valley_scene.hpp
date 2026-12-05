// --scene valley | valley-dusk (M15, Fig. 2 et 3 de la vitrine) : le paysage de valley_layout.hpp envoyé au GPU. Remplace la
// cour de la démo (DemoScene n'est pas créée) : cinq maillages PBR (relief, objets, rivière, lumières, fond sans éclairage), un
// soleil qui projette ses ombres en cascade (--shadows on), une lumière du ciel sans ombre et, au crépuscule, une lumière
// ponctuelle par lanterne. Aucun plugin de rendu en plus : tout passe par SceneRenderer::drawMesh.
#pragma once

#include "Scene/valley_layout.hpp"

#include <orosmo/core/error.hpp>
#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/material.hpp>
#include <orosmo/renderer/mesh.hpp>
#include <orosmo/renderer/scene_renderer.hpp>
#include <orosmo/renderer/shadow_feature.hpp>
#include <orosmo/rhi/device.hpp>

#include <array>
#include <memory>
#include <vector>

namespace demo
{

class ValleyScene
{
  public:
    // Ombres du préréglage (--shadow-quality) adaptées au paysage : portée × 1,875 (150 m au lieu de 80 en « high »), casters
    // cherchés plus loin vers le soleil rasant.
    static orosmo::renderer::ShadowSettings shadowSettings(orosmo::renderer::ShadowSettings preset);

    // `shadows` non nul (--shadows on) : matériaux récepteurs, relief et objets enregistrés comme casters fixes.
    orosmo::core::Result<> init(orosmo::rhi::Device &device, orosmo::renderer::ShadowFeature *shadows, ValleyMood mood);
    // Entre SceneRenderer::setCamera et endFrame.
    orosmo::core::Result<> render(orosmo::renderer::SceneRenderer &renderer);
    void destroy();

    std::uint32_t meshDraws() const noexcept { return static_cast<std::uint32_t>(meshes_.size()); }
    std::uint32_t lightCount() const noexcept { return static_cast<std::uint32_t>(lights_.lights().size()); }

  private:
    std::shared_ptr<orosmo::renderer::PbrDefaults> defaults_;
    std::array<orosmo::renderer::Mesh, 5> meshes_; // relief, objets, rivière, lumières, fond
    orosmo::renderer::LightManager lights_;
    orosmo::renderer::ShadowFeature *shadows_ = nullptr;
    std::vector<orosmo::renderer::ShadowFeature::CasterId> casters_;
};

} // namespace demo
