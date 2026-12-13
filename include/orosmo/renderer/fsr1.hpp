// REN-20b (M10 bis L4b) : AMD FidelityFX Super Resolution 1 (FSR1) comme mode de mise à l'échelle (`IUpscaleMode`, passe
// « upscale » du graphe). Deux passes plein écran, shaders GLSL portés du code d'AMD (licence MIT, A139 Q5 ; mentions dans
// `shaders/rhi/post/fsr1_*.{glsl,frag}` et `THIRD_PARTY_NOTICES.md`) :
//   1. EASU (Edge Adaptive Spatial Upsampling, `fsr1_easu.frag`) : de la résolution de rendu à la taille de sortie, dans une
//      texture intermédiaire gardée par le mode ;
//   2. RCAS (Robust Contrast Adaptive Sharpening, `fsr1_rcas.frag`) : renforcement de la netteté, à la taille de sortie, vers la
//      destination. `sharpness` en stops comme chez AMD (`FsrRcasCon`) : 0 = netteté maximale, chaque stop la divise par deux.
//
// Choisi par l'application, jamais par défaut (le mode actif d'un `SceneRenderer` reste `BilinearBlitUpscaleMode`) :
//     auto fsr = enableFsr1(renderer, context);          // crée, enregistre et active le mode « fsr1 »
//     (*fsr)->setSettings({.sharpness = 0.5f});           // facultatif
//     renderer.setRenderScale(0.77f);                     // ou DynamicResolution (échelle variable)
//
// Place dans l'image : la passe « upscale » s'exécute après la scène et tous les post-traitements (TAA, bloom, tonemapping,
// étalonnage, FXAA/SMAA, vignettage), donc sur l'image tonemappée (LDR) et anticrénelée, comme le recommande AMD (« after
// tonemapping but before film grain or composite of the UI »). FSR1 attend des valeurs dans [0, 1] encodées pour l'affichage :
// une scène HDR sans tonemapping (`TonemapFeature` désactivé) est hors de ses conditions d'emploi (G1082).
//
// Échelle variable (résolution dynamique) : les constantes d'EASU (`FsrEasuCon`) dépendent des tailles de la source et de la sortie ;
// elles sont recalculées sur le CPU à chaque changement de l'une d'elles (`constantUpdates`), et la texture intermédiaire est
// refaite seulement quand la taille ou le format de sortie change. À l'échelle 1, `SceneRenderer::setRenderScale(1)` coupe la mise à
// l'échelle : copie 1:1, FSR1 n'est pas exécuté et l'image est identique à l'octet (règle 2).
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/pipeline_cache.hpp"
#include "orosmo/renderer/render_context.hpp"
#include "orosmo/renderer/shader_library.hpp"
#include "orosmo/renderer/upscaling.hpp"
#include "orosmo/rhi/device.hpp"

#include <glm/vec4.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace orosmo::renderer
{

class SceneRenderer;

struct Fsr1Settings
{
    // Atténuation de RCAS en stops (`FsrRcasCon`) : 0 = netteté maximale, N > 0 = netteté divisée par 2^N. Fini, dans [0, 20].
    // 0,2 : valeur par défaut usuelle des intégrations de FSR1.
    float sharpness = 0.2f;
    // Faux : EASU seul, écrit directement dans la destination (pas de texture intermédiaire ni de RCAS).
    bool sharpen = true;
};

// Constantes d'EASU (`FsrEasuCon` d'AMD) en flottants : `viewport` = partie utile de la source (toute la source ici), `input` =
// taille de la texture source, `output` = taille de sortie. con3.zw porte la taille de sortie (lue par `fsr1_easu.frag`).
struct Fsr1EasuConstants
{
    glm::vec4 con0{0.0f};
    glm::vec4 con1{0.0f};
    glm::vec4 con2{0.0f};
    glm::vec4 con3{0.0f};
};
Fsr1EasuConstants fsr1EasuConstants(rhi::Extent2D viewport, rhi::Extent2D input, rhi::Extent2D output) noexcept;
// Netteté linéaire de RCAS (`FsrRcasCon`) : 2^(-stops).
float fsr1RcasSharpness(float stops) noexcept;

class Fsr1UpscaleMode final : public IUpscaleMode
{
  public:
    static constexpr const char *kName = "fsr1";

    // Compile `post/fsr1_easu.frag` et `post/fsr1_rcas.frag` (avec `blit.vert`) depuis `shaderDirectory` (shaders/rhi/).
    // kInvalidArgument si les réglages sont hors bornes ; erreur du compilateur de shaders sinon.
    static core::Result<std::unique_ptr<Fsr1UpscaleMode>> create(rhi::Device &device, ShaderLibrary &library, PipelineCache &pipelines,
                                                                 const std::filesystem::path &shaderDirectory,
                                                                 const Fsr1Settings &settings = {});
    static core::Result<std::unique_ptr<Fsr1UpscaleMode>> create(const RenderContext &context, const Fsr1Settings &settings = {})
    {
        return create(context.device(), context.library(), context.pipelines(), context.shaderDirectory(), settings);
    }
    static core::Result<> validate(const Fsr1Settings &settings);

    ~Fsr1UpscaleMode() override;
    Fsr1UpscaleMode(const Fsr1UpscaleMode &) = delete;
    Fsr1UpscaleMode &operator=(const Fsr1UpscaleMode &) = delete;

    std::string name() const noexcept override { return kName; }
    core::Result<> upscale(FrameContext &context, const RenderTarget &source, const UpscaleTarget &destination) override;
    // Libère la texture intermédiaire et les groupes de liaison (le mode cesse d'être actif) ; refaits à la prochaine image.
    void shutdown() override;

    // Refusés (kInvalidArgument, rien ne change) hors bornes ; pris en compte à la prochaine image.
    core::Result<> setSettings(const Fsr1Settings &settings);
    const Fsr1Settings &settings() const noexcept { return settings_; }

    // Constantes d'EASU de la dernière image et nombre de fois où elles ont été recalculées (changement de taille).
    const Fsr1EasuConstants &easuConstants() const noexcept { return constants_; }
    std::uint64_t constantUpdates() const noexcept { return constantUpdates_; }
    // Texture intermédiaire (sortie d'EASU, nulle avant la première image ou sans RCAS) et nombre de fois où elle a été créée.
    rhi::TextureHandle intermediate() const noexcept { return intermediate_; }
    std::uint64_t intermediateAllocations() const noexcept { return intermediateAllocations_; }

  private:
    Fsr1UpscaleMode(rhi::Device &device, PipelineCache &pipelines) : device_(device), pipelines_(pipelines) {}
    core::Result<> ensureIntermediate(rhi::Extent2D size, rhi::Format format);
    core::Result<> drawPass(rhi::CommandEncoder &encoder, const ShaderProgram &program, rhi::TextureHandle input, rhi::TextureHandle target,
                            rhi::Format format, std::span<const std::byte> push, const char *passName);
    void releaseGroups();

    rhi::Device &device_;
    PipelineCache &pipelines_;
    Fsr1Settings settings_;
    std::shared_ptr<ShaderProgram> easu_;
    std::shared_ptr<ShaderProgram> rcas_;
    rhi::SamplerHandle sampler_;
    std::vector<rhi::BindGroupHandle> groups_; // groupes de l'image précédente (destruction différée par le RHI)

    rhi::Extent2D constantsInput_{};
    rhi::Extent2D constantsOutput_{};
    Fsr1EasuConstants constants_{};
    std::uint64_t constantUpdates_ = 0;

    rhi::TextureHandle intermediate_;
    rhi::Extent2D intermediateSize_{};
    rhi::Format intermediateFormat_ = rhi::Format::kRGBA8Unorm;
    std::uint64_t intermediateAllocations_ = 0;
};

// Crée le mode FSR1, l'enregistre dans `renderer` et l'active (`setActiveUpscaleMode("fsr1")`). Rend le mode (possédé par le
// renderer, valable autant que lui). À appeler une fois par renderer (un second appel enregistrerait un second mode « fsr1 »,
// jamais activé : le premier de ce nom l'est). kUnsupported si le renderer refuse de l'activer (l'ancien mode reste alors actif).
core::Result<Fsr1UpscaleMode *> enableFsr1(SceneRenderer &renderer, rhi::Device &device, ShaderLibrary &library, PipelineCache &pipelines,
                                           const std::filesystem::path &shaderDirectory, const Fsr1Settings &settings = {});
core::Result<Fsr1UpscaleMode *> enableFsr1(SceneRenderer &renderer, const RenderContext &context, const Fsr1Settings &settings = {});

} // namespace orosmo::renderer
