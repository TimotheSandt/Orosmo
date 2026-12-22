// Points d'extension de fin d'image : mises à l'échelle (upscale), post-traitements, génération d'images. Mêmes concepts et mêmes
// champs que l'ancien dossier `Graphics/Upscaling/`, exprimés avec des handles du RHI et des commandes explicites.
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/fullscreen_blit.hpp"
#include "orosmo/renderer/render_target.hpp"
#include "orosmo/rhi/device.hpp"

#include <glm/vec2.hpp>

#include <cstdint>
#include <string>

namespace orosmo::renderer
{

enum class UpscaleQualityMode : std::uint8_t
{
    kNative,
    kQuality,
    kBalanced,
    kPerformance,
    kUltraPerformance,
};

enum class UpscaleAlphaMode : std::uint8_t
{
    kOpaque,
    kStraight,
    kPremultiplied,
};

enum class FrameGenerationQualityMode : std::uint8_t
{
    kOff,
    kOn,
};

struct UpscaleRequirements
{
    bool needsColor = true;
    bool needsDepth = false;
    bool needsMotionVectors = false;
    bool needsExposure = false;
    bool needsReactiveMask = false;
    bool needsTransparencyMask = false;
    bool needsJitter = false;
    bool needsHistory = false;
};

struct UpscaleInput
{
    rhi::TextureHandle color;
    rhi::TextureHandle depth;
    rhi::TextureHandle motionVectors;
    rhi::TextureHandle exposure;
    rhi::TextureHandle reactiveMask;
    rhi::TextureHandle transparencyMask;
    rhi::TextureHandle historyColor;
    glm::vec2 renderResolution{0.0f};
    glm::vec2 outputResolution{0.0f};
    glm::vec2 jitter{0.0f};
    float sharpness = 0.0f;
    float deltaTimeSeconds = 0.0f;
    UpscaleAlphaMode alphaMode = UpscaleAlphaMode::kOpaque;
    // Historique à ignorer. Mode qui demande l'historique du renderer (`needsHistory`) : demande de `resetTemporalHistory` ou
    // historique du renderer absent (première image, changement de taille, image ratée). Mode qui garde le sien (`needsHistory`
    // faux, TAAU, A147) : la demande de `SceneRenderer::resetTemporalHistory` (coupure de scène, téléportation), ou une image
    // précédente où le mode n'a pas tourné (mise à l'échelle coupée, image ratée). Un changement d'échelle ne la déclenche pas.
    bool resetHistory = false;
};

struct UpscaleOutput
{
    rhi::TextureHandle output;
    rhi::TextureHandle newHistoryColor;
};

struct FrameGenerationInput
{
    rhi::TextureHandle currentColor;
    rhi::TextureHandle previousColor; // couleur de l'image PRÉCÉDENTE à la résolution de rendu (l'historique est mis à jour après)
    rhi::TextureHandle depth;         // exige depthAsTexture
    rhi::TextureHandle motionVectors; // exige la cible de vecteurs de mouvement
    glm::vec2 renderResolution{0.0f};
    glm::vec2 outputResolution{0.0f};
    glm::vec2 jitter{0.0f};
    float deltaTimeSeconds = 0.0f;
    bool resetHistory = false; // vrai aux coupures de scène et aux téléportations de caméra
};

struct FrameGenerationOutput
{
    // Image intermédiaire produite (nulle : le mode n'en a pas produit, ou l'a présentée lui-même). Exposée par
    // `SceneRenderer::generatedFrame()` jusqu'à l'image suivante ; le mode en reste propriétaire.
    rhi::TextureHandle generatedFrame;
};

struct UpscaleModeDesc
{
    std::string name;
    UpscaleQualityMode quality = UpscaleQualityMode::kNative;
    UpscaleRequirements requirements{};
    bool supportsReactiveMask = false;
    bool supportsTransparencyMask = false;
    bool supportsAlphaComposition = false;
    bool supportsJitter = false;
};

struct FrameGenerationModeDesc
{
    std::string name;
    FrameGenerationQualityMode quality = FrameGenerationQualityMode::kOff;
    bool needsDepth = false;
    bool needsMotionVectors = true;
    bool needsHistory = true;
};

// Ce que reçoit chaque extension pendant `SceneRenderer::endFrame` : le périphérique, l'encodeur de l'image (aucune passe ouverte)
// et l'outil de copie plein écran.
struct FrameContext
{
    rhi::Device &device;
    rhi::CommandEncoder &encoder;
    FullscreenBlit &blit;
};

struct UpscaleTarget
{
    rhi::TextureHandle texture;
    rhi::Format format = rhi::Format::kRGBA8Unorm;
    rhi::Extent2D size{};
};

class IUpscaleMode
{
  public:
    virtual ~IUpscaleMode() = default;
    virtual std::string name() const noexcept = 0;
    virtual bool supports(const rhi::Capabilities &capabilities) const noexcept
    {
        (void)capabilities;
        return true;
    }
    virtual core::Result<> upscale(FrameContext &context, const RenderTarget &source, const UpscaleTarget &destination) = 0;
    virtual UpscaleRequirements requirements() const noexcept { return {}; }
    // Appelé par `SceneRenderer::setActiveUpscaleMode` avant que le mode devienne actif (faux : refusé, l'ancien mode reste), et
    // `shutdown` quand il cesse de l'être (remplacé, désactivé, renderer détruit). Un mode simple n'a rien à faire.
    virtual bool initialize(rhi::Device &device)
    {
        (void)device;
        return true;
    }
    virtual void shutdown() {}
    // Vrai pour un IAdvancedUpscaleMode : le renderer lui passe toutes les entrées (`execute`) sans RTTI.
    virtual bool advanced() const noexcept { return false; }
    // M10 bis L13 (A147) : mode temporel (TAAU) exécuté aussi à l'échelle 1, comme anticrénelage sans agrandissement (son
    // historique à la taille de sortie traverse ainsi le passage par l'échelle 1 de la résolution dynamique). Faux (défaut) : à
    // l'échelle 1, `SceneRenderer::setRenderScale(1)` coupe la mise à l'échelle et la scène est copiée 1:1 (règle 2).
    virtual bool runsAtNativeScale() const noexcept { return false; }
    // M10 bis L13 (A147) : longueur de la suite de Halton du jitter quand ce mode s'exécute à l'échelle `renderScale` (0 : celle du
    // renderer, `SceneRenderer::setJitterSequenceLength`). Un upscaler temporel en veut plus quand l'échelle baisse.
    virtual std::uint32_t jitterSequenceLength(float renderScale) const noexcept
    {
        (void)renderScale;
        return 0;
    }
};

class IAdvancedUpscaleMode : public IUpscaleMode
{
  public:
    virtual const UpscaleModeDesc &description() const noexcept = 0;
    virtual bool isSupported(const rhi::Capabilities &capabilities) const noexcept = 0;
    bool initialize(rhi::Device &device) override = 0;
    void shutdown() override = 0;
    virtual core::Result<> execute(FrameContext &context, const UpscaleInput &input, UpscaleOutput &output) = 0;

    bool advanced() const noexcept final { return true; }
    UpscaleRequirements requirements() const noexcept override { return description().requirements; }
    bool supports(const rhi::Capabilities &capabilities) const noexcept override { return isSupported(capabilities); }
    core::Result<> upscale(FrameContext &context, const RenderTarget &source, const UpscaleTarget &destination) override
    {
        UpscaleInput input;
        input.color = source.color(0);
        input.renderResolution = {static_cast<float>(source.width()), static_cast<float>(source.height())};
        input.outputResolution = {static_cast<float>(destination.size.width), static_cast<float>(destination.size.height)};
        UpscaleOutput output;
        output.output = destination.texture;
        return execute(context, input, output);
    }
};

class IPostProcessPass
{
  public:
    virtual ~IPostProcessPass() = default;
    virtual std::string name() const noexcept = 0;
    virtual core::Result<> process(FrameContext &context, RenderTarget &target) = 0;
};

class IFrameGenerationMode
{
  public:
    virtual ~IFrameGenerationMode() = default;
    virtual const FrameGenerationModeDesc &description() const noexcept = 0;
    virtual bool isSupported(const rhi::Capabilities &capabilities) const noexcept = 0;
    virtual bool initialize(rhi::Device &device) = 0;
    virtual void shutdown() = 0;
    virtual core::Result<> generateFrame(FrameContext &context, const FrameGenerationInput &input, FrameGenerationOutput &output) = 0;
};

// Mode par défaut : copie la cible de rendu sur la destination avec un filtre bilinéaire (ancien « bilinear-blit »).
class BilinearBlitUpscaleMode final : public IUpscaleMode
{
  public:
    std::string name() const noexcept override { return "bilinear-blit"; }
    core::Result<> upscale(FrameContext &context, const RenderTarget &source, const UpscaleTarget &destination) override
    {
        return context.blit.copy(context.encoder, source.color(0), context.blit.linearSampler(), destination.texture, destination.format,
                                 "upscale");
    }
};

} // namespace orosmo::renderer
