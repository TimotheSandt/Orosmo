#include "game.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "ui/views/demo_view.gen.h"
#include "ui/views/performance_view.gen.h"
#include <orosmo/core/log.hpp>
#include <orosmo/core/paths.hpp>
#include <orosmo/core/system.hpp>
#include <orosmo/renderer/draw_list.hpp>
#include <orosmo/renderer/forward_plus.hpp>
#include <orosmo/renderer/fsr1.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/taau.hpp>
#include <orosmo/ui/window_input.hpp>

namespace platform = orosmo::platform;
namespace rd = orosmo::renderer;
namespace rhi = orosmo::rhi;
namespace ui = orosmo::ui;
using orosmo::core::Profiler;

namespace
{
constexpr const char *kShaderDirectory = GET_RESOURCE_PATH("shader/rhi");
constexpr float kFixedStep = 1.0f / 60.0f;
constexpr float kDefaultOrthoHeight = 18.0f;
} // namespace

// Plugin de rendu de la démo (REN-01, demo::FrameOverlay) : l'interface (CanvasRenderer, inchangé) puis, si l'image passe par la
// cible « composed », la présentation : passes du graphe de l'image, après la mise à l'échelle de la scène. Le contenu des passes
// reste celui d'avant M5 (`Game::renderUi`, copie étirée). Une interface refusée (liste ou cible invalide) ne casse pas l'image :
// elle n'est ni comptée ni capturée (uiFailed).
orosmo::core::Result<> Game::registerOverlay()
{
    auto added = this->sceneRenderer->addFeature(std::make_unique<demo::FrameOverlay>(
        [this](rhi::CommandEncoder &encoder, rhi::TextureHandle target) { this->uiFailed = !this->renderUi(encoder, target); },
        [this](rhi::CommandEncoder &encoder, rhi::TextureHandle composedTexture) { this->present(encoder, composedTexture); }));
    if (!added)
    {
        return orosmo::core::makeError(added.error().code, "Failed to register the overlay pass: " + added.error().message);
    }
    this->overlay = static_cast<demo::FrameOverlay *>(*added);
    return {};
}

Game::Game(bool headlessMode, int width, int height, rhi::Backend backend)
    : window("Orosmo", width, height, platform::WindowState::kWindowed), requestedWidth(width), requestedHeight(height), selectedBackend(backend),
      headless(headlessMode)
{
}

orosmo::core::Result<std::unique_ptr<Game>> Game::create(bool headless, int width, int height, rhi::Backend backend, std::uint32_t framesInFlight)
{
    std::unique_ptr<Game> game(new Game(headless, width, height, backend));
    game->framesInFlight = framesInFlight;
    if (auto r = game->createGraphics(); !r)
    {
        return std::unexpected(r.error());
    }
    return game;
}

orosmo::core::Result<> Game::createGraphics()
{
    using orosmo::core::ErrorCode;
    using orosmo::core::makeError;
    LOG_TRACE("Initializing window");
    rhi::DeviceDesc desc;
    desc.backend = this->selectedBackend;
    desc.framesInFlight = this->framesInFlight;
#ifdef DEBUG
    desc.validation = true;
#else
    desc.validation = false;
#endif
    desc.syncValidation = this->headless; // en fenêtre, trop chère pour jouer (G1307) ; les contrôles et captures sont sans fenêtre
    desc.threadValidation = this->headless; // de même (G1374)
    if (this->headless)
    {
        desc.surface.size = {static_cast<std::uint32_t>(this->requestedWidth), static_cast<std::uint32_t>(this->requestedHeight)};
    }
    else
    {
        if (!this->window.init([&]() { (void)rhi::prepareWindowHints(desc); }))
        {
            return makeError(ErrorCode::kUnsupported, "Failed to initialize the window (no display?)");
        }
        desc.surface.nativeWindow = this->window.getWindow();
    }
    auto created = rhi::createDevice(desc);
    if (!created)
    {
        this->window.close();
        return makeError(created.error().code, "Failed to create the graphics device: " + created.error().message);
    }
    this->device = std::move(*created);
    const auto &caps = this->device->capabilities();
    LOG_INFO("Graphics device: ", caps.deviceName, " (", caps.driverVersion, ")");
    if (!caps.deviceName.empty() && !caps.driverVersion.empty())
    {
        this->uiState.deviceInfo = caps.deviceName + " (" + caps.driverVersion + ")";
    }
    else if (!caps.deviceName.empty())
    {
        this->uiState.deviceInfo = caps.deviceName;
    }
    else
    {
        this->uiState.deviceInfo = std::string(demo::backendDisplayName(this->selectedBackend));
    }

    // Cache SPIR-V sur disque (à côté du cache de pipelines Vulkan, Orosmo/pipeline_cache) : les lancements suivants ne
    // recompilent plus le GLSL (shaderc). Clé = source prétraitée et étage : un shader modifié est recompilé.
    rd::ShaderLibraryConfig shaderConfig;
    if (const std::filesystem::path data = orosmo::core::system::userDataDirectory(); !data.empty())
    {
        shaderConfig.cacheDirectory = data / "Orosmo" / "shader_cache";
    }
    this->shaders = std::make_unique<rd::ShaderLibrary>(*this->device, std::move(shaderConfig));
    this->pipelines = std::make_unique<rd::PipelineCache>(*this->device);
    auto createdSceneRenderer = rd::SceneRenderer::create(*this->device, *this->shaders, *this->pipelines, {.shaderDirectory = kShaderDirectory});
    if (!createdSceneRenderer)
    {
        return makeError(createdSceneRenderer.error().code, "Failed to create the scene renderer: " + createdSceneRenderer.error().message);
    }
    this->sceneRenderer = std::move(*createdSceneRenderer);
    auto canvasCreated = rd::CanvasRenderer::create(*this->device, *this->shaders, *this->pipelines, kShaderDirectory);
    if (!canvasCreated)
    {
        return makeError(canvasCreated.error().code, "Failed to create the 2D renderer: " + canvasCreated.error().message);
    }
    this->canvas = std::move(*canvasCreated);

    if (auto r = this->registerOverlay(); !r)
    {
        return r;
    }

    this->gpuTimers = std::make_unique<rd::ProfilerGpuTimerFactory>(*this->device);
    Profiler::SetGpuTimerFactory(this->gpuTimers.get());
    this->keyRender = Profiler::MakeKey("Render");
    this->keyUpdate = Profiler::MakeKey("CPU/Update");
    this->keyRecordScene = Profiler::MakeKey("RecordScene");
    this->keyGraph = Profiler::MakeKey("CPU/Graph");
    this->keySubmit = Profiler::MakeKey("CPU/Submit");
    this->keySwapBuffers = Profiler::MakeKey("SwapBuffers");
    if (!this->headless)
    {
        // Cadence reliée à la fenêtre et au périphérique : vsync du périphérique, limiteur d'images de la fenêtre.
        this->pacer.bind([this](bool enabled) { this->device->setVSync(enabled); }, [this](int maxFps) { this->window.setMaxFPS(maxFps); });
    }
    return {};
}

void Game::setFramePacing(rd::FramePacing pacing)
{
    this->pacer.setMode(pacing);
    const rd::FramePacing &now = this->pacer.current();
    this->uiState.pacingMode = static_cast<int>(now.mode);
    this->uiState.fpsLimit = now.fpsLimit;
}

void Game::setGpuTimings(demo::GpuTimingsMode mode)
{
    this->gpuTimingsMode = mode;
    this->uiState.gpuTimings = static_cast<int>(mode);
    this->applyGpuTimings();
}

void Game::setRenderGraphCaching(bool enabled)
{
    if (this->sceneRenderer)
    {
        this->sceneRenderer->setRenderGraphCaching(enabled);
    }
}

std::uint64_t Game::graphBuildCount() const noexcept { return this->sceneRenderer ? this->sceneRenderer->graphBuildCount() : 0; }

void Game::setDirectPresentation(bool enabled)
{
    this->uiState.directPresentation = enabled;
    if (this->device)
    {
        this->device->setDirectPresentation(enabled);
    }
}

// Minuteries GPU : seulement si le panneau de performances affiche des temps GPU (ou si elles sont forcées).
void Game::applyGpuTimings()
{
    const bool wanted = demo::gpuTimingsWanted(this->gpuTimingsMode, this->uiMode, this->performance.level);
    if (wanted != Profiler::GpuTimingsEnabled())
    {
        Profiler::SetGpuTimingsEnabled(wanted);
    }
}

Game::~Game() { this->stop(); }

orosmo::core::Result<> Game::createPostEffects()
{
    const bool aaOn = this->antiAliasingMode != rd::AntiAliasingMode::kNone;
    const bool cameraOn = this->dofSettings.has_value() || this->motionBlurShutter.has_value(); // REN-20
    if (this->postMode == demo::PostMode::kNone && !aaOn && !cameraOn)
    {
        return {}; // rien d'enregistré : graphe et image identiques à ceux d'avant les post-traitements et l'anticrénelage
    }
    // Ordre de docs/03 §11 : 3D (scene, transparents, 2D monde de --scene mixed) -> post-traitements -> interface et présentation.
    // Les effets sont enregistrés après les plugins de la scène, et l'interface est réenregistrée après eux.
    this->sceneRenderer->removeFeature("demo.overlay");
    this->overlay = nullptr;
    // REN-19 : TAA avant les effets (scène HDR), FXAA / SMAA après (valeurs affichées).
    std::shared_ptr<rd::PostContext> aaContext;
    if (aaOn || cameraOn)
    {
        auto context = rd::PostContext::create(*this->device, *this->shaders, *this->pipelines, kShaderDirectory);
        if (!context)
        {
            return orosmo::core::makeError(context.error().code, "Failed to create the anti-aliasing: " + context.error().message);
        }
        aaContext = *context;
    }
    if (this->antiAliasingMode == rd::AntiAliasingMode::kTaa)
    {
        auto taa = rd::addTemporalAntiAliasing(*this->sceneRenderer, aaContext);
        if (!taa)
        {
            return orosmo::core::makeError(taa.error().code, "Failed to create the TAA: " + taa.error().message);
        }
        this->antiAliasing.taa = *taa;
        (*taa)->settings().sceneDepth = this->taaSceneDepth;
        (*taa)->settings().stableClip = this->taaStableClip;
    }
    if (cameraOn) // REN-20 : après le TAA, avant l'exposition, le bloom et le tonemapping (camera_effects.hpp)
    {
        if (auto created = this->createCameraEffects(aaContext); !created)
        {
            return created;
        }
    }
    if (this->postMode != demo::PostMode::kNone)
    {
        auto added = rd::addPostEffects(*this->sceneRenderer, *this->device, *this->shaders, *this->pipelines, kShaderDirectory);
        if (!added)
        {
            return orosmo::core::makeError(added.error().code, "Failed to create the post-processing effects: " + added.error().message);
        }
        this->post = *added;
    }
    if (this->antiAliasingMode == rd::AntiAliasingMode::kFxaa || this->antiAliasingMode == rd::AntiAliasingMode::kSmaa)
    {
        auto edge = rd::addEdgeAntiAliasing(*this->sceneRenderer, aaContext);
        if (!edge)
        {
            return orosmo::core::makeError(edge.error().code, "Failed to create the anti-aliasing: " + edge.error().message);
        }
        this->antiAliasing = *edge;
        this->antiAliasing.smaa->settings().onOutput = this->smaaOnOutput;
    }
    if (auto r = this->registerOverlay(); !r)
    {
        return r;
    }
    if (aaOn)
    {
        if (auto selected = this->antiAliasing.select(this->antiAliasingMode); !selected)
        {
            return selected;
        }
        LOG_INFO("Anti-aliasing: ", rd::toString(this->antiAliasingMode));
    }
    if (this->postMode == demo::PostMode::kNone)
    {
        return {};
    }
    // Les couleurs de la démo sont écrites en sRGB et lues comme linéaires (pas de linéarisation des matériaux) : l'image HDR,
    // encodée en sRGB en sortie, est plus claire que l'image LDR. Exposition neutre.
    this->post.tonemap->setEnabled(true);
    this->post.tonemap->settings().tonemapper = rd::Tonemapper::kAces;
    this->post.tonemap->settings().exposureEv = 0.0f;
    if (this->postMode == demo::PostMode::kBloom || this->postMode == demo::PostMode::kFull)
    {
        this->post.bloom->setEnabled(true);
        this->post.bloom->settings().threshold = 0.8f;
        this->post.bloom->settings().intensity = 0.15f;
    }
    if (this->postMode == demo::PostMode::kFull)
    {
        if (this->post.autoExposure != nullptr)
        {
            this->post.autoExposure->setEnabled(true);
            this->post.autoExposure->settings().key = 0.18f;
        }
        // Étalonnage chaud et un peu plus contrasté, calculé (aucun fichier) : rouge relevé, bleu baissé, courbe en S douce.
        rd::ColorLut lut = rd::identityLut(17);
        for (glm::vec3 &c : lut.values)
        {
            const glm::vec3 s = c * c * (3.0f - 2.0f * c);
            const glm::vec3 contrast = glm::mix(c, s, 0.35f);
            c = glm::clamp(contrast * glm::vec3(1.06f, 1.0f, 0.9f) + glm::vec3(0.015f, 0.005f, 0.0f), 0.0f, 1.0f);
        }
        if (auto r = this->post.colorGrading->setLut(lut); !r)
        {
            return r;
        }
        this->post.colorGrading->setEnabled(true);
        this->post.vignette->setEnabled(true);
    }
    LOG_INFO("Post-processing: HDR scene, ", rd::toString(this->post.tonemap->settings().tonemapper), " tonemapping",
             this->post.bloom->enabled() ? ", bloom" : "", this->post.autoExposure != nullptr && this->post.autoExposure->enabled() ? ", auto exposure" : "",
             this->post.colorGrading->enabled() ? ", LUT, vignette" : "");
    return this->post.sync(*this->sceneRenderer);
}

// REN-20 (A162 point 10) : --dof et --motion-blur. Chaque effet n'est enregistré que s'il est demandé (le flou exige le mouvement,
// déclaré par init() avant les programmes de maillage) ; même ordre et mêmes réglages que `rd::addCameraEffects`.
orosmo::core::Result<> Game::createCameraEffects(const std::shared_ptr<rd::PostContext> &context)
{
    if (this->dofSettings)
    {
        if (!rd::DepthOfFieldFeature::supportedBy(this->device->capabilities()))
        {
            LOG_WARNING("--dof: the device has fewer than two color attachments, no depth of field");
        }
        else
        {
            auto dof = rd::DepthOfFieldFeature::create(context);
            if (!dof)
            {
                return orosmo::core::makeError(dof.error().code, "Failed to create the depth of field: " + dof.error().message);
            }
            (*dof)->settings() = *this->dofSettings;
            auto added = this->sceneRenderer->addFeature(std::move(*dof));
            if (!added)
            {
                return orosmo::core::makeError(added.error().code, "Failed to create the depth of field: " + added.error().message);
            }
            this->cameraEffects.depthOfField = static_cast<rd::DepthOfFieldFeature *>(*added);
            LOG_INFO("Depth of field: focus ", this->dofSettings->focusDistance, " m, f/", this->dofSettings->aperture, ", focal length ",
                     this->dofSettings->focalLength > 0.0f ? std::to_string(this->dofSettings->focalLength) + " mm" : std::string("from the field of view"));
        }
    }
    if (this->motionBlurShutter)
    {
        auto blur = rd::MotionBlurFeature::create(context);
        if (!blur)
        {
            return orosmo::core::makeError(blur.error().code, "Failed to create the motion blur: " + blur.error().message);
        }
        (*blur)->settings().shutter = *this->motionBlurShutter;
        auto added = this->sceneRenderer->addFeature(std::move(*blur));
        if (!added)
        {
            return orosmo::core::makeError(added.error().code, "Failed to create the motion blur: " + added.error().message);
        }
        this->cameraEffects.motionBlur = static_cast<rd::MotionBlurFeature *>(*added);
        LOG_INFO("Motion blur: intensity (shutter) ", *this->motionBlurShutter);
    }
    this->sceneRenderer->setDepthAsTextureEnabled(true); // les deux effets lisent la profondeur de la scène
    return {};
}

orosmo::core::Result<> Game::init()
{
    this->refreshViewSize();

    this->resetCamera();
    this->camera.setFovDegrees(this->uiState.scene.fovDegrees);
    this->camera.setNearPlane(0.1f);
    this->camera.setFarPlane(1000.0f);
    this->camera.setAspect(static_cast<unsigned>(this->viewWidth), static_cast<unsigned>(this->viewHeight));

    // REN-35 : le mode de debug demande ses AOV AVANT le chargement du programme de maillage, compilé avec leurs macros (sans mode,
    // aucune macro : le programme et la cible de scène sont ceux d'avant).
    if (auto set = this->sceneRenderer->setDebugView(this->debugView); !set)
    {
        return orosmo::core::makeError(set.error().code, "Failed to set the debug view: " + set.error().message);
    }
    // Le TAA lit l'AOV de mouvement, que les objets instanciés écrivent depuis M10 bis L10 : la demande est gardée (le message
    // reste prévu pour un refus futur), avant la déclaration des AOV et DemoScene::initInstances.
    if (const demo::AntiAliasingDecision aa = demo::resolveAntiAliasing(this->antiAliasingMode, this->instanceCount); !aa.message.empty())
    {
        LOG_WARNING(aa.message);
        std::cerr << aa.message << '\n';
        this->antiAliasingMode = aa.mode;
    }
    // M10 bis L13 : --upscale. Le TAAU remplace l'anticrénelage et lit le mouvement (les instances l'écrivent depuis L10) ; activé ici, avant
    // le chargement des programmes de maillage, pour qu'ils écrivent l'AOV de mouvement.
    // Le paysage ignore --instances (voir plus bas) : seul le nombre d'instances réellement rendues compte.
    const std::uint32_t renderedInstances = this->landscape != demo::SceneLandscape::kNone ? 0u : this->instanceCount;
    if (const demo::UpscaleDecision up = demo::resolveUpscale(this->upscaleChoice, this->antiAliasingMode, renderedInstances); !up.message.empty())
    {
        LOG_WARNING(up.message);
        std::cerr << up.message << '\n';
        this->upscaleChoice = up.upscale;
        this->antiAliasingMode = up.antiAliasing;
    }
    if (this->upscaleChoice == demo::UpscaleChoice::kFsr1)
    {
        if (auto fsr = rd::enableFsr1(*this->sceneRenderer, *this->device, *this->shaders, *this->pipelines, kShaderDirectory); !fsr)
        {
            return orosmo::core::makeError(fsr.error().code, "Failed to create the FSR1 upscaling: " + fsr.error().message);
        }
    }
    else if (this->upscaleChoice == demo::UpscaleChoice::kTaau)
    {
        rd::TaauSettings settings;
        settings.stableClip = this->taaStableClip;
        if (auto taau = rd::enableTaau(*this->sceneRenderer, *this->device, *this->shaders, *this->pipelines, kShaderDirectory, settings); !taau)
        {
            return orosmo::core::makeError(taau.error().code, "Failed to create the TAAU upscaling: " + taau.error().message);
        }
    }
    if (this->startRenderScale)
    {
        this->uiState.scene.renderScale = *this->startRenderScale;
    }
    if (this->upscaleChoice != demo::UpscaleChoice::kBilinear || this->startRenderScale)
    {
        LOG_INFO("Upscaling: ", demo::upscaleChoiceName(this->upscaleChoice), ", render scale ", this->uiState.scene.renderScale);
    }
    // REN-20 : le flou de mouvement lit le mouvement, demandé ici pour la même raison que le TAA (ci-dessous).
    if (this->motionBlurShutter)
    {
        if (auto declared = this->sceneRenderer->declareAov(rd::Aov::kMotion); !declared)
        {
            return orosmo::core::makeError(declared.error().code, "Failed to request the motion blur input: " + declared.error().message);
        }
    }
    // REN-20 : --dynamic-resolution ; minuteries GPU si le périphérique a des horodatages (règle 11), sinon temps CPU de l'image.
    if (this->dynamicBudgetMs)
    {
        rd::DynamicResolutionSettings dynamicSettings;
        dynamicSettings.targetFrameTimeMs = *this->dynamicBudgetMs;
        auto dynamic = rd::DynamicResolution::create(dynamicSettings);
        if (!dynamic)
        {
            return orosmo::core::makeError(dynamic.error().code, "Failed to create the dynamic resolution: " + dynamic.error().message);
        }
        this->dynamicResolution.emplace(std::move(*dynamic));
        auto timer = this->dynamicResolution->attachGpuTimer(*this->device);
        const bool gpuTimed = timer.has_value();
        if (!timer && timer.error().code != orosmo::core::ErrorCode::kUnsupported)
        {
            // Vraie erreur (pas l'absence d'horodatages) : signalée, puis repli sur le temps CPU de l'image.
            LOG_WARNING("Dynamic resolution: GPU timers failed (", timer.error().message, "); CPU frame time used");
        }
        this->dynamicResolution->setEnabled(true);
        LOG_INFO("Dynamic resolution: budget ", *this->dynamicBudgetMs, " ms, scale ", dynamicSettings.minScale, " to ", dynamicSettings.maxScale,
                 gpuTimed ? " (GPU timers)" : (timer.error().code == orosmo::core::ErrorCode::kUnsupported ? " (no timestamp queries: CPU frame time)" : " (CPU frame time)"));
    }
    // REN-19 : le TAA lit le mouvement et la profondeur linéaire (celle de la scène avec --taa-scene-depth on) ; demandés ici pour que
    // le programme de maillage les écrive (le plugin, enregistré plus tard après les plugins de la scène, les exige aussi).
    if (this->antiAliasingMode == rd::AntiAliasingMode::kTaa)
    {
        const rd::AovSet inputs = this->taaSceneDepth ? rd::AovSet{rd::Aov::kMotion} : rd::AovSet{rd::Aov::kMotion, rd::Aov::kLinearDepth};
        for (const rd::Aov aov : inputs.list())
        {
            if (auto declared = this->sceneRenderer->declareAov(aov); !declared)
            {
                return orosmo::core::makeError(declared.error().code, "Failed to request the TAA inputs: " + declared.error().message);
            }
        }
    }
    // REN-04 : forward+ (pré-passe de profondeur + clusters en compute) si demandé et possible ; sinon forward (règle 11).
    bool forwardPlus = false;
    if (this->lightingMode == demo::LightingMode::kForwardPlus)
    {
        auto enabled = rd::enableForwardPlus(*this->sceneRenderer, *this->device, *this->shaders, *this->pipelines, kShaderDirectory);
        if (enabled)
        {
            forwardPlus = true;
            this->forwardPlusActive = true;
            LOG_INFO("Lighting: clustered forward+ (", (*enabled)->settings().gridX, "x", (*enabled)->settings().gridY, "x",
                     (*enabled)->settings().gridZ, " clusters, ", (*enabled)->settings().maxLightsPerCluster, " lights per cluster)");
        }
        else
        {
            LOG_WARNING("Lighting: forward+ unavailable, using forward: ", enabled.error().message);
        }
    }
    const bool valleyScene = this->landscape != demo::SceneLandscape::kNone;
    if (valleyScene && this->shadowsEnabled)
    {
        this->shadowSettings = demo::ValleyScene::shadowSettings(this->shadowSettings.value_or(rd::ShadowSettings{}));
    }
    rd::ShadowFeature *shadowFeature = nullptr;
    if (this->shadowsEnabled)
    {
        auto shadows = rd::ShadowFeature::create(*this->device, *this->shaders, *this->pipelines, kShaderDirectory, this->shadowSettings.value_or(rd::ShadowSettings{}));
        if (!shadows)
        {
            return orosmo::core::makeError(shadows.error().code, "Failed to create the shadows: " + shadows.error().message);
        }
        auto added = this->sceneRenderer->addFeature(std::move(*shadows));
        if (!added)
        {
            return std::unexpected(added.error());
        }
        shadowFeature = static_cast<rd::ShadowFeature *>(*added);
        this->shadowFeature = shadowFeature;
        if (shadowFeature->settings().contactShadows)
        {
            this->sceneRenderer->setDepthAsTextureEnabled(true); // M10 bis L11 : les ombres de contact relisent la profondeur de la scène
        }
    }
    if (valleyScene)
    {
        // M15 : le paysage remplace la cour ; --instances, --lights et --debug-view visent la cour et sont sans effet ici.
        if (this->instanceCount > 0 || this->pointLightCount > 0)
        {
            LOG_WARNING("--scene valley: --instances and --lights apply to the courtyard scene and are ignored");
        }
        this->instanceCount = 0;
        this->valley = std::make_unique<demo::ValleyScene>();
        const demo::ValleyMood mood = this->landscape == demo::SceneLandscape::kValleyDusk ? demo::ValleyMood::kDusk : demo::ValleyMood::kDay;
        if (auto ready = this->valley->init(*this->device, shadowFeature, mood); !ready)
        {
            return orosmo::core::makeError(ready.error().code, "Failed to initialize the valley scene: " + ready.error().message);
        }
        this->uiState.scene.fovDegrees = demo::kValleyFovDegrees;
        this->camera.setFovDegrees(demo::kValleyFovDegrees);
        this->resetCamera();
    }
    else
    {
        this->scene = std::make_unique<demo::DemoScene>();
        this->scene->setShadows(shadowFeature);
        this->scene->setDebugOptions(this->debugView, this->freezeFrustum);
        // REN-35 (G1043) : les vues « cascades » et « clusters » ne montrent rien sans la fonctionnalité qu'elles lisent ;
        // l'image reste celle d'avant (macros inertes), on prévient au lieu de changer l'éclairage ou les ombres tout seul.
        if (this->debugView == rd::DebugView::kCascades && shadowFeature == nullptr)
        {
            LOG_WARNING("--debug-view cascades: no shadows in this scene, the view shows nothing (use --shadows on)");
        }
        if (this->debugView == rd::DebugView::kClusters && !this->forwardPlusActive)
        {
            LOG_WARNING("--debug-view clusters: forward+ is off, the view shows nothing (use --lighting forwardplus)");
        }
        if (auto ready = this->scene->init(*this->device, *this->shaders, kShaderDirectory, this->pointLightCount,
                                           this->sceneRenderer->shaderDefines()); !ready)
        {
            return orosmo::core::makeError(ready.error().code, "Failed to initialize the demo scene: " + ready.error().message);
        }
        if (auto ready = this->scene->initInstances(*this->device, *this->shaders, *this->pipelines, kShaderDirectory, this->instanceCount); !ready)
        {
            return orosmo::core::makeError(ready.error().code, "Failed to create the instanced objects: " + ready.error().message);
        }
    }
    if (this->scene && this->gpuDriven && this->instanceCount > 0)
    {
        // REN-29 : culling GPU si possible ; sinon (règle 11) le culling CPU reste en place.
        if (auto enabled = this->scene->enableGpuDriven(*this->sceneRenderer, *this->device, *this->shaders, *this->pipelines, kShaderDirectory);
            !enabled)
        {
            LOG_WARNING("GPU-driven: unavailable, using CPU culling: ", enabled.error().message);
        }
    }

    if (this->mixedScene)
    {
        // Les plugins du mélange passent AVANT l'interface et la présentation : on réenregistre ces dernières après eux.
        this->sceneRenderer->removeFeature("demo.overlay");
        this->mixed = std::make_unique<demo::MixedScene>();
        if (auto ready = this->mixed->init(*this->device, *this->shaders, *this->pipelines, *this->sceneRenderer, kShaderDirectory); !ready)
        {
            return orosmo::core::makeError(ready.error().code, "Failed to initialize the mixed scene: " + ready.error().message);
        }
        if (shadowFeature != nullptr && this->transparentShadow)
        {
            if (auto casters = this->mixed->addShadowCasters(*shadowFeature, *this->transparentShadow); !casters)
            {
                return orosmo::core::makeError(casters.error().code, "Failed to register the pane shadows: " + casters.error().message);
            }
        }
        if (auto r = this->registerOverlay(); !r)
        {
            return r;
        }
    }

    if (this->animScene)
    {
        // M6 : personnage skinné (glTF généré, écrit puis relu) et foule ; dessinés dans la passe de scène, aucun plugin en plus.
        demo::AnimSceneOptions animOptions;
        animOptions.workDirectory = std::filesystem::temp_directory_path() / "orosmo-demo-anim";
        animOptions.crowdDefines = forwardPlus ? rd::forwardPlusDefines() : std::vector<rd::Define>{};
        animOptions.modelDefines = this->sceneRenderer->shaderDefines(); // forward+ et AOV (A75.3)
        this->anim = std::make_unique<demo::AnimScene>();
        if (auto ready = this->anim->init(*this->device, *this->shaders, *this->pipelines, kShaderDirectory, std::move(animOptions)); !ready)
        {
            return orosmo::core::makeError(ready.error().code, "Failed to initialize the anim scene: " + ready.error().message);
        }
        this->lastAnimReload = std::chrono::steady_clock::now();
    }

    if (auto created = this->createPostEffects(); !created)
    {
        return created;
    }
    if (auto created = this->createUi(); !created)
    {
        return created;
    }
    this->warmUp();

    LOG_INFO("Game initialized");
    return {};
}

// Préchauffe (fenêtre seulement) : le premier dessin de la scène, du HUD et de l'onglet courant de l'interface complète compile
// les shaders, crée les pipelines, construit les atlas de glyphes (un par taille de police) et téléverse les textures. Fait dans
// la boucle, ce travail figeait la première image de chaque mode (jusqu'à 2 s à la première ouverture de l'interface complète).
// Ici, avant la boucle : une image par mode, encodée et soumise mais jamais présentée (le backbuffer est réécrit par la première
// vraie image). Sautée sans fenêtre : les captures et les tests n'en ont pas besoin et leurs images n'en dépendent pas.
void Game::warmUp()
{
    if (this->headless)
    {
        return;
    }
    const auto start = std::chrono::steady_clock::now();
    const demo::UiMode savedMode = this->uiMode;
    this->refreshViewSize();
    const glm::vec2 viewport{static_cast<float>(this->viewWidth), static_cast<float>(this->viewHeight)};
    ui::InputFrame idle;
    idle.deltaTime = 0.0f; // aucune entrée, aucune animation : l'état de l'interface ne bouge pas

    // L'onglet ouvert par Échap seulement : chaque onglet peut demander d'autres tailles de police (0,3 à 1,5 s d'atlas chacun),
    // tous les préparer ajouterait plusieurs secondes au démarrage.
    int frames = 0;
    for (const demo::UiMode mode : {demo::UiMode::kOff, demo::UiMode::kHud, demo::UiMode::kFull})
    {
        this->uiMode = mode;
        if (mode == demo::UiMode::kFull && this->fullUi)
        {
            this->fullUi->update(idle, viewport);
        }
        else if (mode == demo::UiMode::kHud && this->hudUi)
        {
            this->hudUi->update(idle, viewport);
        }
        this->uiState.refreshLiveImages(mode == demo::UiMode::kFull && this->fullUi != nullptr);
        if (!this->beginFrame())
        {
            break;
        }
        this->render();
        this->gpuTimers->setEncoder(nullptr);
        if (auto submitted = this->device->submit(std::move(this->frameEncoder)); !submitted)
        {
            LOG_WARNING("Warm-up: frame refused: ", submitted.error().message);
        }
        this->sceneError.reset();
        this->uiFailed = false;
        ++frames;
    }
    this->device->waitIdle();
    this->uiMode = savedMode;
    LOG_INFO("Warm-up: ", frames, " frames in ", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(), " ms");
}

void Game::stop()
{
    if (this->stopped)
    {
        return;
    }
    this->stopped = true;

    if (this->device)
    {
        this->device->waitIdle();
    }
    Profiler::SetGpuTimerFactory(nullptr);
    Profiler::SetGpuTimingsEnabled(true); // état par défaut du Profiler pour la suite du processus (tests)
    Profiler::ClearGpuQueries(); // les minuteurs en attente référencent le périphérique
    this->dynamicResolution.reset(); // REN-20 : ses minuteries GPU sont au périphérique
    this->cameraEffects = {};         // possédés par sceneRenderer
    if (this->mixed)
    {
        this->mixed->destroy();
        this->mixed.reset();
    }
    if (this->anim)
    {
        this->anim->destroy();
        this->anim.reset();
    }
    if (this->valley)
    {
        this->valley->destroy();
        this->valley.reset();
    }
    if (this->scene)
    {
        this->scene->destroy();
        this->scene.reset();
    }
    // Ordre critique : `fullUi` et `hudUi` référencent `uiState`, `performance`, `font` (qui référence `text`) et `watcher`.
    this->debugTools.reset();
    this->fullUi.reset();
    this->uiState.ui = nullptr;
    this->hudUi.reset();
    this->font.reset();
    this->text.reset();
    this->watcher.reset();
    // Ordre inverse de la création : tout ce qui référence le périphérique avant lui, la fenêtre en dernier.
    this->frameEncoder.reset();
    this->composed.reset();
    this->uiTarget.reset();
    this->canvas.reset();
    this->overlay = nullptr; // possédé par le renderer
    this->sceneRenderer.reset();
    this->pipelines.reset();
    this->shaders.reset();
    this->gpuTimers.reset();
    this->device.reset();
    this->window.close();
}

// Logical size of the picture: the window's, except while capturing or headless (fixed size, reproducible images).
void Game::refreshViewSize()
{
    const bool fixedSize = !this->captureDirectory.empty() || this->headless;
    this->viewWidth = fixedSize ? this->requestedWidth : this->window.getWidth();
    this->viewHeight = fixedSize ? this->requestedHeight : this->window.getHeight();
    // Pixels réels : sur un écran à échelle (DPI), le tampon d'image est plus grand que la fenêtre. L'interface reste en
    // coordonnées logiques (la taille de la vue) ; le canevas la projette sur les pixels.
    this->pixelWidth = this->viewWidth;
    this->pixelHeight = this->viewHeight;
    if (!fixedSize)
    {
        this->window.getFramebufferSize(this->pixelWidth, this->pixelHeight);
    }
}

void Game::resetCamera()
{
    if (this->landscape != demo::SceneLandscape::kNone)
    {
        this->camera.setPosition(demo::valleyCameraPosition());
        this->camera.lookAt(demo::valleyCameraTarget());
    }
    else
    {
        this->camera.setPosition(demo::DemoScene::defaultCameraPosition());
        this->camera.setOrientation(demo::DemoScene::defaultCameraOrientation());
    }
    const glm::vec3 forward = this->camera.orientation();
    this->uiState.cameraYawRadians = std::atan2(forward.x, -forward.z);
}

void Game::applySceneParams()
{
    const demo::DemoSceneParams &params = this->uiState.scene;
    this->camera.setFovDegrees(std::clamp(params.fovDegrees, 15.0f, 120.0f));
    if (params.projection == demo::ProjectionMode::kOrthographic)
    {
        this->camera.setOrthographic(kDefaultOrthoHeight);
    }
    else
    {
        this->camera.setPerspective();
    }
    this->camera.setWireframe(params.wireframe || this->cameraController.wireframeRequested());
    this->sceneRenderer->setCameraRelative(params.cameraRelative);
    const float clampedScale = std::clamp(params.renderScale, 0.25f, 1.0f);
    this->sceneRenderer->setRenderScale(clampedScale);
    this->sceneRenderer->setUpscalingEnabled(clampedScale < 0.999f);
}

void Game::enableCapture(std::string directory, std::uint32_t frames)
{
    this->captureDirectory = std::move(directory);
    this->captureFrames = frames;
}

void Game::setPerfReport(std::string path, std::uint32_t frames, std::uint32_t warmupFrames, orosmo::renderer::PerfReportInfo info)
{
    this->perfReportPath = std::move(path);
    this->perfFrames = frames;
    this->perfInfo = std::move(info);
    this->perfRecorder = std::make_unique<orosmo::renderer::PerfRecorder>(warmupFrames, this->device.get());
}

orosmo::core::Result<> Game::writePerfReport()
{
    if (!this->perfRecorder)
    {
        return orosmo::core::makeError(orosmo::core::ErrorCode::kUnsupported, "writePerfReport: no --perf-report");
    }
    // Sans fenêtre, toute sortie avant `perfFrames` images est un échec (image non commencée ou refusée) : pas de rapport partiel.
    if (this->perfInterrupted || this->headlessFrameFailed)
    {
        return orosmo::core::makeError(orosmo::core::ErrorCode::kCancelled,
                                       "writePerfReport: a frame could not be started or was refused (submit or scene failed), measurement interrupted after " +
                                           std::to_string(this->perfRecorder->frames()) + " frames: no report written");
    }
    // Mesures GPU des dernières images : le GPU fini, publiées par le Profiler avant d'être lues par `report` (revue de la PR #153).
    this->device->waitIdle();
    Profiler::Process();
    const rhi::Capabilities &caps = this->device->capabilities();
    orosmo::renderer::PerfReportInfo info = this->perfInfo;
    info.backend = caps.backend;
    info.device = caps.deviceName;
    info.driver = caps.driverVersion;
    // Taille de la dernière image mesurée ; sans image mesurée, la taille demandée (revue de la PR #153).
    info.width = static_cast<std::uint32_t>(std::max(this->perfWidth > 0 ? this->perfWidth : this->requestedWidth, 0));
    info.height = static_cast<std::uint32_t>(std::max(this->perfHeight > 0 ? this->perfHeight : this->requestedHeight, 0));
    info.headless = this->headless;
    info.vsync = !this->headless && this->pacer.current().mode == orosmo::renderer::FramePacingMode::kVSync;
    if (auto written = orosmo::renderer::writePerfReport(this->perfReportPath, this->perfRecorder->report(std::move(info), *this->device)); !written)
    {
        return written;
    }
    LOG_INFO("Performance report written to ", this->perfReportPath, " (", this->perfRecorder->measuredFrames(), " measured frames)");
    return {};
}

void Game::run()
{
    if (this->headless)
    {
        // Sans fenêtre : captureFrames images à pas de temps fixe (déterministe), puis la capture éventuelle ; --perf-report :
        // perfFrames images.
        const std::uint32_t totalFrames = this->perfRecorder ? this->perfFrames : std::max(this->captureFrames, 1u);
        for (std::uint32_t frame = 0; frame < totalFrames; ++frame)
        {
            const auto frameStart = std::chrono::steady_clock::now();
            Profiler::Profile(this->keyUpdate, [&]() { this->update(); });
            if (this->headlessFrameFailed || this->captureFailed)
            {
                return;
            }
            if (!this->beginFrame())
            {
                LOG_ERROR(1, "Headless: the frame could not be started");
                this->headlessFrameFailed = true;
                this->perfInterrupted = true; // revue de la PR #153 : pas de rapport partiel
                return;
            }
            Profiler::ProfileGPU(this->keyRender, &Game::render, this);
            this->endFrame();
            this->recordFrameTime(frameStart);
            if (this->headlessFrameFailed || this->captureFailed)
            {
                return;
            }
        }
        return;
    }
    while (!this->window.shouldClose())
    {
        if (!this->window.newFrame())
        {
            continue;
        }

        const auto frameStart = std::chrono::steady_clock::now();
        Profiler::Profile(this->keyUpdate, [&]() { this->update(); });
        if (this->window.shouldClose())
        {
            break;
        }
        if (!this->beginFrame())
        {
            continue;
        }
        Profiler::ProfileGPU(this->keyRender, &Game::render, this);
        this->endFrame();
        this->recordFrameTime(frameStart);
        if (this->perfRecorder && (this->perfInterrupted || this->perfRecorder->frames() >= this->perfFrames))
        {
            break; // M10 bis L15 : --perf-report, toutes les images relevées (préchauffage compris, comme sans fenêtre) ou image refusée
        }
    }
}

// Temps CPU d'une image : de la mise à jour à la fin de la présentation (sans l'attente du limiteur de Window::newFrame ni
// l'écriture des captures PNG). Le panneau sépare le travail de l'attente (beginFrame et present du périphérique : image
// précédente encore au GPU, vsync) ; le bilan de fin donne les deux.
void Game::recordFrameTime(std::chrono::steady_clock::time_point frameStart)
{
    const auto elapsed = std::chrono::steady_clock::now() - frameStart - this->captureTime;
    this->captureTime = {};
    const float cpuMs = std::chrono::duration<float, std::milli>(elapsed).count();
    const float waitMs = std::min(std::chrono::duration<float, std::milli>(this->frameWait).count(), cpuMs);
    this->frameWait = {};
    this->frameTimesMs.push_back(cpuMs);
    this->frameWaitMs.push_back(waitMs);
    if (this->perfRecorder && !this->lastFrameSubmitted)
    {
        // Revue de la PR #153 : une image refusée (soumission ou scène en échec) n'est pas une mesure ; la mesure est interrompue.
        this->perfInterrupted = true;
    }
    else if (this->perfRecorder)
    {
        // M10 bis L15 : graphe de l'image qui vient d'être soumise ; minuteries GPU actives si ce fournisseur est installé.
        orosmo::renderer::PerfFrame measured;
        measured.frameMs = cpuMs;
        measured.waitMs = waitMs;
        measured.gpuTimers = this->device->capabilities().timestampQueries && Profiler::GpuTimingsEnabled() &&
                             Profiler::GetGpuTimerFactory() == this->gpuTimers.get();
        this->perfRecorder->recordFrame(measured, &this->sceneRenderer->renderGraph(), *this->device);
        this->perfWidth = this->pixelWidth; // taille de cette image (une fenêtre agrandie ensuite ne change pas le rapport)
        this->perfHeight = this->pixelHeight;
    }
    const float intervalMs = this->lastFrameStart ? std::chrono::duration<float, std::milli>(frameStart - *this->lastFrameStart).count() : 0.0f;
    this->lastFrameStart = frameStart;
    // GPU : dernière mesure résolue de « Render » (requêtes de temps, quelques images de retard) ; 0 sans requêtes de temps.
    const float gpuMs = this->device->capabilities().timestampQueries && Profiler::GpuTimingsEnabled()
                            ? static_cast<float>(static_cast<double>(Profiler::GetLastTime("Render").count()) * 1e-6)
                            : 0.0f;
    this->performance.pushFrame(cpuMs - waitMs, gpuMs, intervalMs, waitMs);
    if (this->debugTools)
    {
        this->debugTools->frames().push(cpuMs - waitMs, gpuMs, intervalMs, waitMs); // profileur des outils de debug
    }
    // Diagnostic des gels : une image en fenêtre au-delà de kFrameSpikeMs est journalisée avec la part de la mise à jour (le
    // reste est le rendu, l'encodage et la présentation). Les premières images (préparation) ne comptent pas.
    constexpr float kFrameSpikeMs = 200.0f;
    if (!this->headless && this->frameTimesMs.size() > 10 && cpuMs > kFrameSpikeMs)
    {
        LOG_WARNING("Frame spike: ", cpuMs, " ms (update ", static_cast<double>(Profiler::GetLastTime("CPU/Update").count()) * 1e-6,
                    " ms, interval ", intervalMs, " ms, ", this->pixelWidth, "x", this->pixelHeight, ")");
    }
}

PerformanceSample Game::samplePerformance() const
{
    PerformanceSample s;
    this->performance.fpsFromHistory(s);
    s.frameCpuMs = this->performance.averageCpuMs();
    s.frameWaitMs = this->performance.averageWaitMs();
    s.windowFps = this->window.getAverageFPS();
    if (this->device->capabilities().timestampQueries && Profiler::GpuTimingsEnabled())
    {
        s.gpuMs = Profiler::GetAverageTimeMs("Render");
        for (const std::string &pass : this->sceneRenderer->renderGraph().executionOrder())
        {
            s.gpuPasses.emplace_back(pass, Profiler::GetAverageTimeMs(this->sceneRenderer->renderGraph().profilePrefix() + pass));
        }
    }
    s.updateMs = Profiler::GetAverageTimeMs("CPU/Update");
    s.recordMs = Profiler::GetAverageTimeMs("RecordScene");
    s.graphMs = Profiler::GetAverageTimeMs("CPU/Graph");
    s.submitMs = Profiler::GetAverageTimeMs("CPU/Submit");
    s.presentMs = Profiler::GetAverageTimeMs("SwapBuffers");
    if (this->valley)
    {
        s.sceneMeshes = this->valley->meshDraws();
        s.lights = this->valley->lightCount();
    }
    if (this->scene)
    {
        s.sceneMeshes = this->scene->meshDraws();
        s.lights = this->scene->lightCount();
        if (this->instanceCount > 0 && !this->scene->lastInstancesGpuDriven())
        {
            s.instancedDraws = this->scene->instanceDrawStats().drawCalls;
            s.instances = this->scene->instanceDrawStats().instances;
            s.visibleObjects = this->scene->instanceVisibility().cull.visible;
            s.objects = this->scene->instanceVisibility().objects;
        }
    }
    if (this->anim && this->anim->crowdActive() && !s.instancedDraws)
    {
        // --scene anim : la foule (un draw call instancié par primitive skinnée) dans les compteurs d'objets instanciés.
        s.instancedDraws = this->anim->crowdStats().drawCalls;
        s.instances = this->anim->crowdStats().instances;
    }
    if (this->shadowFeature != nullptr)
    {
        s.shadowDraws = this->shadowFeature->stats().drawCalls;
    }
    if (this->uiMode != demo::UiMode::kOff && this->canvas)
    {
        s.uiDraws = this->canvas->stats().drawCalls;
    }
    s.backend = std::string(demo::backendDisplayName(this->selectedBackend));
    s.device = this->uiState.deviceInfo;
    s.outputWidth = static_cast<std::uint32_t>(std::max(this->pixelWidth, 0));
    s.outputHeight = static_cast<std::uint32_t>(std::max(this->pixelHeight, 0));
    s.renderWidth = static_cast<std::uint32_t>(std::max(this->sceneRenderer->frameWidth(), 0));
    s.renderHeight = static_cast<std::uint32_t>(std::max(this->sceneRenderer->frameHeight(), 0));
    s.renderScale = this->sceneRenderer->renderScale();
    // Cadence : sans fenêtre, ni vsync ni limiteur.
    const rd::FramePacing &pacing = this->pacer.current();
    s.pacing = this->headless || pacing.mode == rd::FramePacingMode::kVSync
                   ? (this->headless ? "off" : "on")
                   : (pacing.mode == rd::FramePacingMode::kLimited ? "off, limit " + std::to_string(pacing.fpsLimit) + " FPS" : "off, no limit");
    s.modes = std::string("AA ") + std::string(rd::toString(this->antiAliasingMode)) + "   upscale " +
              std::string(demo::upscaleChoiceName(this->upscaleChoice)) + "   post " + std::string(demo::postModeName(this->postMode)) +
              "   shadows " + (this->shadowFeature != nullptr ? "on " + std::string(demo::shadowQualityLabel(this->shadowSettings.value_or(rd::ShadowSettings{}))) : std::string("off")) + "   lighting " + (this->forwardPlusActive ? "forward+" : "forward");
    s.residentMiB = processResidentMiB();
    return s;
}

void Game::processInput(bool toggleUiJustPressed)
{
    platform::InputManager &inputManager = platform::InputManager::getInstance(this->window.getWindow());
    // Échap n'arrête JAMAIS l'application : hors de l'interface complète, il l'ouvre (la fermeture est gérée après fullUi->update).
    if (toggleUiJustPressed && this->uiMode != demo::UiMode::kFull)
    {
        this->uiMode = demo::UiMode::kFull;
        this->window.setCursorMode(platform::CursorMode::kNormal);
    }

    const bool uiWantsKeyboard = this->fullUi && this->fullUi->wantsKeyboard();
    if (!uiWantsKeyboard && inputManager.isKeyJustPressed(platform::KeyButton::kF11))
    {
        this->window.toggleBorderless();
    }
#ifdef DEBUG
    if (!uiWantsKeyboard && inputManager.isKeyJustPressed(demo::kFullscreenKey))
    {
        this->window.toggleFullscreen();
    }
    if (this->uiMode != demo::UiMode::kFull)
    {
        if (inputManager.isKeyJustPressed(platform::KeyButton::kNum1))
        {
            this->uiState.scene.renderScale = 0.25f;
        }
        if (inputManager.isKeyJustPressed(platform::KeyButton::kNum2))
        {
            this->uiState.scene.renderScale = 0.5f;
        }
        if (inputManager.isKeyJustPressed(platform::KeyButton::kNum3))
        {
            this->uiState.scene.renderScale = 0.75f;
        }
        if (inputManager.isKeyJustPressed(platform::KeyButton::kNum4))
        {
            this->uiState.scene.renderScale = this->uiState.scene.renderScale < 0.999f ? 1.0f : 0.5f;
        }
        if (inputManager.isKeyJustPressed(platform::KeyButton::kNum5))
        {
            this->uiRenderScale = 0.25f;
            this->uiUpscaling = true;
        }
        if (inputManager.isKeyJustPressed(platform::KeyButton::kNum6))
        {
            this->uiRenderScale = 0.5f;
            this->uiUpscaling = true;
        }
        if (inputManager.isKeyJustPressed(platform::KeyButton::kNum7))
        {
            this->uiRenderScale = 0.75f;
            this->uiUpscaling = true;
        }
        if (inputManager.isKeyJustPressed(platform::KeyButton::kNum8))
        {
            this->uiUpscaling = !this->uiUpscaling;
        }
    }
#endif
}

void Game::update()
{
    const bool capturing = !this->captureDirectory.empty();
    float deltaTime = kFixedStep;
    this->refreshViewSize();

    if (this->watcher)
    {
        // Cadence réelle (2 Hz, réglée à la création) : interrogé à chaque image sans coût, quelle que soit la vitesse de la boucle.
        this->watcher->poll();
    }

    const bool wasFullUi = this->uiMode == demo::UiMode::kFull;
    bool escapeJustPressed = false;
    bool f1JustPressed = false;
    bool startJustPressed = false; // Start à la manette : comme Échap
    if (!this->headless)
    {
        if (!capturing)
        {
            const double fps = this->window.getFPS();
            deltaTime = fps > 0.0 ? static_cast<float>(1.0 / fps) : kFixedStep;
            platform::InputManager &inputManager = platform::InputManager::getInstance(this->window.getWindow());
            escapeJustPressed = inputManager.isKeyJustPressed(platform::KeyButton::kEscape);
            this->gamepads.poll(); // à chaque image, interface fermée comprise : Start doit pouvoir l'ouvrir
            const platform::GamepadState *pad = this->gamepads.first();
            const bool startDown = pad != nullptr && pad->pressed(platform::GamepadButton::kStart);
            startJustPressed = startDown && !this->gamepadStartHeld;
            this->gamepadStartHeld = startDown;
            // Ctrl+F : niveau suivant du panneau de performances, sauf si un champ de l'interface complète a le clavier.
            const bool ctrl = inputManager.isKeyPressed(platform::KeyButton::kLeftControl) || inputManager.isKeyPressed(platform::KeyButton::kRightControl) ||
                              inputManager.isKeyJustPressed(platform::KeyButton::kLeftControl) ||
                              inputManager.isKeyJustPressed(platform::KeyButton::kRightControl);
            // Outils de debug (F12) : ils gardent la souris et le clavier qu'ils utilisent (état de l'image précédente).
            const bool toolsHaveMouse = this->debugTools && this->debugTools->wantsMouse();
            const bool toolsHaveKeyboard = this->debugTools && this->debugTools->wantsKeyboard();
            if (this->debugTools && inputManager.isKeyJustPressed(demo::kDebugToolsKey))
            {
                this->debugTools->toggle();
            }
            const bool uiHasKeyboard = toolsHaveKeyboard || (this->uiMode == demo::UiMode::kFull && this->fullUi && this->fullUi->wantsKeyboard());
            if (ctrl && !uiHasKeyboard && inputManager.isKeyJustPressed(platform::KeyButton::kF))
            {
                this->performance.cycleLevel();
                this->performance.sinceRefresh = PerformanceStats::kRefreshSeconds; // textes du nouveau niveau dès cette image
                LOG_INFO("HUD level: ", demo::hudLevelName(this->performance.level));
            }
            f1JustPressed = inputManager.isKeyJustPressed(platform::KeyButton::kF1) && !toolsHaveKeyboard;
            escapeJustPressed = (escapeJustPressed || startJustPressed) && !toolsHaveKeyboard;
            this->processInput(escapeJustPressed || f1JustPressed);
            if (this->uiMode != demo::UiMode::kFull && !toolsHaveMouse && !toolsHaveKeyboard)
            {
                this->cameraController.update(this->window, this->camera, deltaTime, this->viewWidth, this->viewHeight);
            }
        }
    }

    this->applyGpuTimings();
    if (this->scene)
    {
        this->scene->update(deltaTime, this->uiState.scene);
    }
    if (this->anim)
    {
        if (auto animated = this->anim->update(deltaTime); !animated)
        {
            LOG_ERROR(1, "Anim scene: ", animated.error().message);
        }
        // ASSET-05 : texture relue si le fichier a changé, à la cadence du FileWatcher (2 Hz, horloge réelle).
        const auto now = std::chrono::steady_clock::now();
        if (now - this->lastAnimReload >= std::chrono::milliseconds(500))
        {
            this->lastAnimReload = now;
            (void)this->anim->reloadChanged();
        }
    }
    this->performance.tick(deltaTime, [&]() { return this->samplePerformance(); });

    const glm::vec3 forward = this->camera.orientation();
    this->uiState.cameraYawRadians = std::atan2(forward.x, -forward.z);
    this->uiState.tick(deltaTime, deltaTime * 1000.0f);

    const glm::vec2 viewport{static_cast<float>(this->viewWidth), static_cast<float>(this->viewHeight)};

    // Entrées de la fenêtre, lues une fois : outils de debug d'abord (ils sont dessinés au-dessus), puis l'interface complète, qui
    // ne reçoit pas la souris ni le clavier que les outils utilisent.
    ui::InputFrame windowInput;
    windowInput.deltaTime = deltaTime;
    const bool toolsOpen = this->debugTools && this->debugTools->isOpen();
    if (!this->headless && !capturing && (wasFullUi || toolsOpen))
    {
        windowInput = ui::readWindowInput(this->window, deltaTime);
    }
    if (toolsOpen)
    {
        this->debugTools->inspect(this->activeUi());
        this->debugWorld.pull(this->camera);
        this->debugTools->update(windowInput, viewport);
        (void)this->debugWorld.push(this->camera); // valeur modifiée dans l'inspecteur d'entités
        if (this->debugTools->wantsMouse())
        {
            windowInput.mouse = glm::vec2(-1.0e9f);
            windowInput.mouseDown = false;
            windowInput.secondaryDown = false;
            windowInput.wheel = glm::vec2(0.0f);
        }
        if (this->debugTools->wantsKeyboard())
        {
            windowInput.text.clear();
            windowInput.keys.clear();
            windowInput.events.clear();
            windowInput.shortcuts.clear();
        }
    }

    if (this->uiMode == demo::UiMode::kFull && this->fullUi)
    {
        const bool uiTakesEscape = this->fullUi->wantsKeyboard() || this->fullUi->popup() != nullptr || this->fullUi->modalOpen();
        ui::InputFrame input;
        input.deltaTime = deltaTime;

        if (capturing)
        {
            const std::string &targetId = !this->clickId.empty() ? this->clickId : this->hoverId;
            if (!targetId.empty() && this->renderedFrames >= 1)
            {
                ui::Widget *target = this->fullUi->find(targetId);
                if (target == nullptr)
                {
                    LOG_ERROR(1, "Capture: no widget with id '", targetId, "' (--hover / --click)");
                    std::cerr << "Orosmo: no widget with id '" << targetId << "' (--hover / --click)\n";
                    this->captureFailed = true;
                    if (this->headless)
                    {
                        this->headlessFrameFailed = true;
                    }
                    this->window.requestClose();
                    return;
                }
                input.mouse = target->rect().position + target->rect().size * 0.5f;
                input.mouseDown = !this->clickId.empty() && this->renderedFrames == 1;
            }
            if (!this->focusId.empty() && this->renderedFrames >= 1)
            {
                ui::Widget *target = this->fullUi->find(this->focusId);
                if (target == nullptr || !target->canTakeFocus() || !target->visibleInTree())
                {
                    LOG_ERROR(1, "Capture: no visible focusable widget with id '", this->focusId, "' (--focus)");
                    std::cerr << "Orosmo: no visible focusable widget with id '" << this->focusId << "' (--focus)\n";
                    this->captureFailed = true;
                    if (this->headless)
                    {
                        this->headlessFrameFailed = true;
                    }
                    this->window.requestClose();
                    return;
                }
                this->fullUi->focus(target); // comme après Tab : anneau de focus visible
                this->fullUi->setFocusVisible(true);
            }
        }
        else if (!this->headless && wasFullUi)
        {
            input = windowInput;
            this->gamepadNavigator.apply(this->gamepads.first(), input); // UI-09 : croix / stick / A / B / LB / RB
            if (startJustPressed)
                input.navigation.push_back({ui::kKeyEscape, false, {}}); // comme Échap : ferme d'abord un menu ou un dialogue
            if (this->debugTools && this->debugTools->wantsKeyboard())
                input.navigation.clear(); // la console garde le clavier : la manette n'atteint pas l'interface dessous (apply a suivi les appuis)
        }

        this->fullUi->update(input, viewport);

        if (this->uiState.themeRequested)
        {
            this->uiState.themeRequested = false;
            (void)this->loadFullUiTheme(false);
            this->fullUi->layout(viewport);
        }
        if (this->uiState.pacingRequested)
        {
            this->uiState.pacingRequested = false;
            this->setFramePacing({static_cast<rd::FramePacingMode>(std::clamp(this->uiState.pacingMode, 0, 2)), this->uiState.fpsLimit});
            LOG_INFO("Frame pacing: ", rd::describeFramePacing(this->pacer.current()));
        }
        if (this->uiState.directPresentationRequested)
        {
            this->uiState.directPresentationRequested = false;
            this->setDirectPresentation(this->uiState.directPresentation);
            LOG_INFO("Direct presentation: ", this->uiState.directPresentation ? "on" : "off");
        }
        if (this->uiState.gpuTimingsRequested)
        {
            this->uiState.gpuTimingsRequested = false;
            this->setGpuTimings(static_cast<demo::GpuTimingsMode>(std::clamp(this->uiState.gpuTimings, 0, 2)));
            LOG_INFO("GPU timings: ", demo::gpuTimingsModeName(this->gpuTimingsMode));
        }
        if (this->uiState.resetCameraRequested)
        {
            this->uiState.resetCameraRequested = false;
            this->resetCamera();
        }
        if (this->uiState.captureRequested)
        {
            this->uiState.captureRequested = false;
            this->manualCapturePending = true;
        }
        if (this->uiState.quitRequested)
        {
            this->uiState.quitRequested = false;
            this->window.requestClose();
        }
        if (this->uiState.closeUiRequested)
        {
            this->uiState.closeUiRequested = false;
            this->uiMode = demo::UiMode::kHud;
        }

        // Échap referme l'interface complète vers le HUD uniquement si aucun champ, popup ou dialogue ne l'a consommé.
        if (!this->headless && !capturing && wasFullUi && this->uiMode == demo::UiMode::kFull && !uiTakesEscape &&
            !this->fullUi->wantsKeyboard() && this->fullUi->popup() == nullptr && !this->fullUi->modalOpen() && (escapeJustPressed || f1JustPressed))
        {
            this->uiMode = demo::UiMode::kHud;
        }
    }

    if (this->uiMode == demo::UiMode::kHud && this->hudUi)
    {
        ui::InputFrame hudInput;
        hudInput.deltaTime = deltaTime;
        this->hudUi->update(hudInput, viewport);
    }
    // Après la mise à jour de l'interface (onglet et réglages de cette image), avant son dessin par render().
    this->uiState.refreshLiveImages(this->uiMode == demo::UiMode::kFull && this->fullUi != nullptr);
}

bool Game::loadFullUiTheme(bool reportAsError)
{
    const auto themes = this->uiState.themes();
    const std::size_t index =
        (this->uiState.theme >= 0 && static_cast<std::size_t>(this->uiState.theme) < themes.size()) ? static_cast<std::size_t>(this->uiState.theme) : 0u;
    const std::string &themeName = themes[index];
    const std::filesystem::path themePath = std::filesystem::path(GET_RESOURCE_PATH("themes")) / (themeName + ".json");
    bool ok = true;
    if (auto loaded = this->fullUi->themes().load(themePath); !loaded)
    {
        ok = false;
        this->uiState.record("theme error: " + loaded.error().message);
        if (reportAsError)
        {
            LOG_ERROR(1, "UI theme error (", themePath.generic_string(), "): ", loaded.error().message);
        }
    }
    else
    {
        this->uiState.record("theme " + themeName);
    }
    if (this->watcher)
    {
        this->fullUi->themes().watch(*this->watcher);
    }
    return ok;
}

// Interface : police (Roboto, taille de base 48 px), HUD compact (hud.json + performance_view.cui) et interface complète
// (ThemeHost + FileWatcher + demo_view.cui).
orosmo::core::Result<> Game::createUi()
{
    using orosmo::core::ErrorCode;
    using orosmo::core::makeError;
    this->text = std::make_unique<ui::TextRenderer>();
    if (!this->text->init(static_cast<unsigned>(this->viewWidth), static_cast<unsigned>(this->viewHeight)) ||
        !this->text->loadFont(GET_RESOURCE_PATH("fonts/Roboto-Regular.ttf"), "default", 48))
    {
        return makeError(ErrorCode::kNotFound, "UI: cannot load the font " GET_RESOURCE_PATH("fonts/Roboto-Regular.ttf"));
    }
    this->text->setActiveFont("default");
    this->font = std::make_unique<ui::TextRendererFont>(*this->text);

    // Compact HUD
    this->hudUi = std::make_unique<ui::Ui>(*this->font);
    if (auto theme = this->hudUi->themes().load(GET_RESOURCE_PATH("themes/hud.json")); !theme)
    {
        return makeError(theme.error().code, "UI (HUD): " + theme.error().message);
    }
    this->hudUi->setRoot(cui::buildPerformanceView(*this->hudUi, this->performance));

    // Full UI showcase
    this->watcher = std::make_unique<orosmo::core::FileWatcher>();
    this->watcher->setPollInterval(std::chrono::milliseconds(500)); // horloge réelle : 2 Hz, pas le temps simulé de la mise à jour
    this->watcher->setFullScanEvery(4);                             // dossiers parcourus en entier un poll sur 4, fichiers suivis sinon
    this->fullUi = std::make_unique<ui::Ui>(*this->font);
    if (!this->headless)
    {
        ui::useSystemClipboard(*this->fullUi, this->window);
    }
    this->uiState.ui = this->fullUi.get();
    if (!this->uiState.selectThemeByName(this->initialTheme))
    {
        return makeError(ErrorCode::kInvalidArgument, "UI: unknown theme '" + this->initialTheme + "'");
    }
    if (!this->uiState.selectTabByName(this->initialTab))
    {
        return makeError(ErrorCode::kInvalidArgument, "UI: unknown tab '" + this->initialTab + "'");
    }
    if (!this->loadFullUiTheme(true))
    {
        const auto &err = this->fullUi->themes().lastError();
        return makeError(err ? err->code : ErrorCode::kNotFound, "UI: " + (err ? err->message : std::string("failed to load theme")));
    }
    this->fullUi->actions().add("demoAction", [this](const ui::Event &) { this->uiState.record("action  demoAction (ActionRegistry)"); });
    this->fullUi->setRoot(cui::buildDemoView(*this->fullUi, this->uiState, this->performance));
    for (const std::string &missing : this->fullUi->actions().missing())
    {
        LOG_ERROR(1, "UI: unregistered action ", missing);
    }

    // Outils de debug du moteur (UI-04, UI-10) : thème sombre, monde de la démo, commandes de la console.
    this->debugTools = std::make_unique<ui::debug::DebugTools>(*this->font);
    if (auto theme = this->debugTools->ui().themes().load(GET_RESOURCE_PATH("themes/dark.json")); !theme)
    {
        return makeError(theme.error().code, "UI (debug tools): " + theme.error().message);
    }
    if (!this->headless)
    {
        ui::useSystemClipboard(this->debugTools->ui(), this->window);
    }
    if (auto world = this->debugWorld.init(); !world)
    {
        return makeError(world.error().code, "Debug world: " + world.error().message);
    }
    this->debugTools->inspectWorld(&this->debugWorld.world());
    this->debugTools->selectEntity(this->debugWorld.cameraEntity());
    ui::debug::DebugTab tab = ui::debug::DebugTab::kWidgets;
    if (!ui::debug::debugTabFromName(this->initialDebugTab, tab))
    {
        return makeError(ErrorCode::kInvalidArgument, "UI: unknown debug tab '" + this->initialDebugTab + "'");
    }
    this->debugTools->selectTab(tab);
    if (this->initialDebugTools)
    {
        this->debugTools->open();
    }
    this->registerConsoleCommands();
    return {};
}

// Commandes de la console des outils de debug (F12) : elles appellent des fonctions de la démo par leur nom.
void Game::registerConsoleCommands()
{
    using orosmo::core::ErrorCode;
    using orosmo::core::makeError;
    using orosmo::core::Result;
    ui::debug::Console &console = this->debugTools->console();
    auto keep = [](Result<> added)
    {
        if (!added)
        {
            LOG_ERROR(1, "Console: ", added.error().message);
        }
    };
    keep(console.add("hud", "hud <off|fps|full|graph> : performance panel level",
                     [this](std::span<const std::string> args) -> Result<std::string>
                     {
                         const auto level = args.size() == 1 ? demo::parseHudLevel(args[0]) : std::nullopt;
                         if (!level)
                         {
                             return makeError(ErrorCode::kInvalidArgument, "usage: hud <off|fps|full|graph>");
                         }
                         this->performance.level = *level;
                         this->performance.sinceRefresh = PerformanceStats::kRefreshSeconds;
                         return "HUD level: " + std::string(demo::hudLevelName(*level));
                     }));
    keep(console.add("ui", "ui <off|hud|full> : interface shown",
                     [this](std::span<const std::string> args) -> Result<std::string>
                     {
                         static constexpr std::pair<std::string_view, demo::UiMode> kModes[] = {
                             {"off", demo::UiMode::kOff}, {"hud", demo::UiMode::kHud}, {"full", demo::UiMode::kFull}};
                         for (const auto &[name, mode] : kModes)
                         {
                             if (args.size() == 1 && args[0] == name)
                             {
                                 this->uiMode = mode;
                                 return "UI: " + std::string(name);
                             }
                         }
                         return makeError(ErrorCode::kInvalidArgument, "usage: ui <off|hud|full>");
                     }));
    keep(console.add("camera", "camera [reset] : camera position (reset: back to the start)",
                     [this](std::span<const std::string> args) -> Result<std::string>
                     {
                         if (args.size() == 1 && args[0] == "reset")
                         {
                             this->resetCamera();
                         }
                         else if (!args.empty())
                         {
                             return makeError(ErrorCode::kInvalidArgument, "usage: camera [reset]");
                         }
                         const glm::vec3 p = this->camera.position();
                         return "camera at " + ui::text(p.x) + ", " + ui::text(p.y) + ", " + ui::text(p.z);
                     }));
    keep(console.add("quit", "quit : close the demo",
                     [this](std::span<const std::string>) -> Result<std::string>
                     {
                         this->window.requestClose();
                         return std::string("closing");
                     }));
}

// L'interface active se pose sur l'image composée (preserveTarget = true), directement ou via cible réduite (touches 5 à 8).
ui::Ui *Game::activeUi() const noexcept
{
    if (this->uiMode == demo::UiMode::kHud)
    {
        return this->hudUi.get();
    }
    if (this->uiMode == demo::UiMode::kFull)
    {
        return this->fullUi.get();
    }
    return nullptr;
}

bool Game::renderUi(rhi::CommandEncoder &encoder, const rhi::TextureHandle &composedTexture)
{
    ui::Ui *activeUi = this->activeUi();
    const bool toolsOpen = this->debugTools && this->debugTools->isOpen();
    if (activeUi == nullptr && !toolsOpen)
    {
        return true;
    }

    rd::DrawList list;
    if (activeUi != nullptr)
    {
        activeUi->draw(list);
    }
    if (toolsOpen)
    {
        this->debugTools->draw(list); // au-dessus de l'interface ; fermés : rien (UI-13)
    }
    auto failed = [&](const std::string &what, const orosmo::core::Error &error)
    {
        LOG_ERROR(1, what, error.message);
        return false;
    };

    const bool scaled = this->uiUpscaling && this->uiRenderScale < 1.0f;
    if (!scaled)
    {
        auto drawn = this->canvas->render(
            encoder, list, {composedTexture, rhi::Format::kRGBA8Unorm, {static_cast<std::uint32_t>(this->pixelWidth), static_cast<std::uint32_t>(this->pixelHeight)}},
            true);
        return drawn ? true : failed("UI: ", drawn.error());
    }

    const auto w = static_cast<std::uint32_t>(std::max(1.0f, static_cast<float>(this->pixelWidth) * this->uiRenderScale));
    const auto h = static_cast<std::uint32_t>(std::max(1.0f, static_cast<float>(this->pixelHeight) * this->uiRenderScale));
    if (!this->uiTarget.valid())
    {
        auto target = rd::RenderTarget::create(*this->device, {.size = {w, h}, .depth = false, .debugName = "ui"});
        if (!target)
        {
            return failed("UI target: ", target.error());
        }
        this->uiTarget = std::move(*target);
    }
    else if (auto resized = this->uiTarget.resize(w, h); !resized)
    {
        return failed("UI target: ", resized.error());
    }
    rd::FullscreenBlit &blit = this->sceneRenderer->blit();
    if (auto drawn = this->canvas->render(encoder, list, {this->uiTarget.color(0), rhi::Format::kRGBA8Unorm, {w, h}}, false); !drawn)
    {
        return failed("UI: ", drawn.error());
    }
    if (auto composedUi = blit.compose(encoder, this->uiTarget.color(0), blit.linearSampler(), composedTexture, rhi::Format::kRGBA8Unorm, "ui.upscale");
        !composedUi)
    {
        return failed("UI compose: ", composedUi.error());
    }
    return true;
}

// Prépare l'image : backbuffer, image composée à la taille de la vue, encodeur. Faux : on saute l'image (fenêtre réduite, erreur).
bool Game::beginFrame()
{
    this->refreshViewSize();
    this->frameWait = {}; // une tentative refusée (fenêtre réduite) ne reporte pas son attente sur l'image suivante
    const auto waitStart = std::chrono::steady_clock::now();
    auto frame = this->device->beginFrame();
    this->frameWait += std::chrono::steady_clock::now() - waitStart;
    if (!frame)
    {
        return false; // fenêtre réduite
    }
    this->backbuffer = *frame;
    const auto viewW = static_cast<std::uint32_t>(this->pixelWidth);
    const auto viewH = static_cast<std::uint32_t>(this->pixelHeight);
    if (viewW == 0 || viewH == 0)
    {
        return false;
    }
    // Perf M5 : l'image se compose dans le backbuffer (scène copiée par « upscale », interface posée dessus, pas de passe « present »)
    // sauf si elle doit être relue (capture de cette image : ui.png lit la cible « composed ») ou étirée (vue d'une autre taille).
    demo::FrameCompositionQuery query{.view = {viewW, viewH}, .keepComposed = this->captureAfterThisFrame()};
    if (auto desc = this->device->textureDesc(this->backbuffer); desc)
    {
        query.backbuffer = {desc->size.width, desc->size.height};
        query.backbufferFormat = desc->format;
    }
    this->composition = demo::chooseFrameComposition(query);
    // La cible « composed » n'est créée que pour une image qui la demande, puis gardée (captures manuelles répétées).
    if (this->composition == demo::FrameComposition::kComposedTarget)
    {
        if (!this->composed.valid())
        {
            auto target = rd::RenderTarget::create(*this->device, {.size = {viewW, viewH}, .depth = false, .debugName = "composed"});
            if (!target)
            {
                LOG_ERROR(1, "Composed target: ", target.error().message);
                return false;
            }
            this->composed = std::move(*target);
        }
        else if (auto resized = this->composed.resize(viewW, viewH); !resized)
        {
            LOG_ERROR(1, "Composed target: ", resized.error().message);
            return false;
        }
    }
    this->frameEncoder = this->device->createCommandEncoder();
    this->gpuTimers->setEncoder(this->frameEncoder.get()); // les minuteries GPU du Profiler écrivent dans cet encodeur
    return true;
}

void Game::render()
{
    rhi::CommandEncoder &encoder = *this->frameEncoder;
    const auto viewW = static_cast<std::uint32_t>(this->pixelWidth);
    const auto viewH = static_cast<std::uint32_t>(this->pixelHeight);

    this->applySceneParams();
    this->camera.setAspect(viewW, viewH);
    this->sceneRenderer->setOutputResolution(this->pixelWidth, this->pixelHeight);
    const glm::vec4 clear = this->window.getClearColor();
    // Un échec de la scène (pipeline qui ne se lie pas, cible refusée...) rend l'image fausse : elle n'est ni comptée ni capturée.
    auto keep = [&](orosmo::core::Result<> r, const char *step)
    {
        if (!r && !this->sceneError)
        {
            LOG_ERROR(1, "Scene (", step, "): ", r.error().message);
            this->sceneError = r.error();
        }
    };
    // Le graphe de l'image (scène, mise à l'échelle, puis l'interface et, avec la cible « composed », la présentation du plugin de la
    // démo) est exécuté par endFrame ; chaque passe est mesurée par le Profiler sous « RenderGraph/<passe> ».
    const bool toBackbuffer = this->composition == demo::FrameComposition::kBackbuffer;
    const rhi::TextureHandle finalImage = toBackbuffer ? this->backbuffer : this->composed.color(0);
    // A63 : la scène est dessinée droit dans le backbuffer (pas de copie « upscale » 1:1) quand l'image s'y compose, hors capture
    // (scene.png lit la cible de scène) ; pas sur le framebuffer de fenêtre OpenGL, qui ne prend pas la profondeur de la scène.
    this->sceneRenderer->setRenderIntoOutput(toBackbuffer && !this->captureAfterThisFrame() &&
                                             (this->selectedBackend == rhi::Backend::kVulkan || this->headless));
    this->overlay->beginFrame(this->backbuffer, this->composition, this->activeUi() != nullptr || (this->debugTools && this->debugTools->isOpen()));
    if (this->anim)
    {
        keep(this->anim->dispatch(encoder), "anim skinning"); // compute hors passe, avant le graphe de l'image
    }
    if (this->dynamicResolution) // REN-20 : échelle de cette image, début de sa mesure ; le menu de la scène la suit
    {
        if (!this->dynamicResolution->hasGpuTimer() && !this->frameTimesMs.empty())
        {
            (void)this->dynamicResolution->update(this->frameTimesMs.back());
        }
        this->dynamicResolution->beginFrame(*this->sceneRenderer, encoder);
        this->uiState.scene.renderScale = this->sceneRenderer->renderScale(); // DemoScene::render repose la même
    }
    keep(this->sceneRenderer->beginFrame(encoder, {.clearColor = {clear.r, clear.g, clear.b, clear.a}}), "beginFrame");
    keep(this->sceneRenderer->setCamera(this->camera), "setCamera");
    Profiler::Profile(this->keyRecordScene,
                      [&]()
                      {
                          if (this->valley)
                          {
                              keep(this->valley->render(*this->sceneRenderer), "valley scene");
                          }
                          else
                          {
                              keep(this->scene->render(*this->sceneRenderer, this->camera, this->uiState.scene), "scene");
                          }
                      });
    if (this->mixed)
    {
        keep(this->mixed->render(*this->sceneRenderer, this->camera, static_cast<float>(this->renderedFrames) / 60.0f), "mixed scene");
    }
    if (this->anim)
    {
        keep(this->anim->render(*this->sceneRenderer, this->camera), "anim scene");
    }
    Profiler::Profile(this->keyGraph,
                      [&]() { keep(this->sceneRenderer->endFrame(finalImage), "endFrame"); });
    if (this->dynamicResolution)
    {
        this->dynamicResolution->endFrame(encoder);
    }

    // Graphe interrompu (scène refusée) : l'interface et la présentation sont encodées quand même, comme avant le graphe.
    if (!this->overlay->uiDone)
    {
        this->uiFailed = !this->renderUi(encoder, finalImage);
    }
    if (!toBackbuffer && !this->overlay->presented)
    {
        this->present(encoder, finalImage);
    }
}

// Vrai si endFrame enregistrera ui.png (cible « composed ») après cette image : capture manuelle demandée, ou dernière image d'une
// capture --capture (renderedFrames n'est incrémenté qu'après une image réussie, comme le test de endFrame).
bool Game::captureAfterThisFrame() const noexcept
{
    return this->manualCapturePending ||
           (!this->captureDirectory.empty() && !this->captureDone && this->renderedFrames + 1 >= this->captureFrames);
}

// Présentation : l'image composée est copiée (étirée si la vue n'a pas la taille de la fenêtre) sur le backbuffer.
void Game::present(rhi::CommandEncoder &encoder, const rhi::TextureHandle &composedTexture)
{
    (void)this->sceneRenderer->blit().copy(encoder, composedTexture, this->sceneRenderer->blit().linearSampler(), this->backbuffer,
                                           rhi::Format::kRGBA8Unorm, "present");
}

void Game::presentFrame()
{
    const auto waitStart = std::chrono::steady_clock::now();
    Profiler::Profile(this->keySwapBuffers, [&]() { (void)this->device->present(); });
    this->frameWait += std::chrono::steady_clock::now() - waitStart;
}

void Game::endFrame()
{
    this->gpuTimers->setEncoder(nullptr);
    const auto result = Profiler::Profile(this->keySubmit, [&]() { return this->device->submit(std::move(this->frameEncoder)); });
    if (!result)
    {
        LOG_ERROR(1, "Frame: ", result.error().message);
    }
    // Image valide : soumise ET scène dessinée sans erreur (sinon la capture lirait une cible incomplète).
    const bool submitted = result.has_value() && !this->sceneError && !this->uiFailed;
    this->sceneError.reset();
    this->uiFailed = false;

    this->lastFrameSubmitted = submitted;
    if (!submitted)
    {
        if (this->headless)
        {
            this->headlessFrameFailed = true;
        }
        if (!this->captureDirectory.empty())
        {
            this->captureFailed = true;
            this->window.requestClose();
        }
        this->presentFrame();
        return;
    }

    ++this->renderedFrames;

    // Les enregistrements PNG (lecture GPU, encodage) ne comptent pas dans le temps de l'image (recordFrameTime).
    const auto captureStart = std::chrono::steady_clock::now();
    if (this->manualCapturePending)
    {
        this->manualCapturePending = false;
        std::error_code ec;
        const std::filesystem::path outDir("capture");
        std::filesystem::create_directories(outDir, ec);
        const auto sceneSaved = this->sceneRenderer->saveColorPng(outDir / "scene.png");
        const auto uiSaved = rd::savePng(*this->device, this->composed.color(0), outDir / "ui.png");
        if (sceneSaved && uiSaved)
        {
            const std::string message = "Saved capture/scene.png and capture/ui.png";
            LOG_INFO(message);
            this->uiState.record(message);
            if (this->fullUi)
            {
                this->fullUi->notify(message, ui::NotificationKind::kSuccess);
            }
        }
        else
        {
            const std::string detail = !sceneSaved ? sceneSaved.error().message : uiSaved.error().message;
            const std::string message = "Capture failed: " + detail;
            LOG_ERROR(1, message);
            this->uiState.record(message);
            if (this->fullUi)
            {
                this->fullUi->notify(message, ui::NotificationKind::kError);
            }
        }
    }

    if (!this->captureDirectory.empty() && !this->captureDone && this->renderedFrames >= this->captureFrames)
    {
        std::error_code ec;
        const std::filesystem::path outDir(this->captureDirectory);
        std::filesystem::create_directories(outDir, ec);
        const auto sceneSaved = this->sceneRenderer->saveColorPng(outDir / "scene.png");
        const auto uiSaved = rd::savePng(*this->device, this->composed.color(0), outDir / "ui.png");
        if (!sceneSaved)
        {
            LOG_ERROR(1, "Capture scene.png: ", sceneSaved.error().message);
        }
        if (!uiSaved)
        {
            LOG_ERROR(1, "Capture ui.png: ", uiSaved.error().message);
        }
        this->captureDone = sceneSaved.has_value() && uiSaved.has_value();
        if (!this->captureDone)
        {
            this->captureFailed = true;
        }
        this->window.requestClose();
    }
    this->captureTime = std::chrono::steady_clock::now() - captureStart;

    this->presentFrame();
}
