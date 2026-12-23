#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "demo_game/camera_controller.hpp"
#include "demo_game/frame_overlay.hpp"
#include "scene/anim_scene.hpp"
#include "scene/demo_scene.hpp"
#include "scene/mixed_scene.hpp"
#include "scene/valley_scene.hpp"
#include "demo_game/debug_world.hpp"
#include "ui/demo_ui_state.hpp"
#include "ui/performance_stats.hpp"
#include "launch_options.hpp"

#include <orosmo/core/error.hpp>
#include <orosmo/core/file_watcher.hpp>
#include <orosmo/core/profiler.hpp>
#include <orosmo/platform/gamepad.hpp>
#include <orosmo/platform/input_manager.hpp>
#include <orosmo/platform/window.hpp>
#include <orosmo/renderer/antialiasing.hpp>
#include <orosmo/renderer/camera.hpp>
#include <orosmo/renderer/camera_effects.hpp>
#include <orosmo/renderer/canvas_renderer.hpp>
#include <orosmo/renderer/dynamic_resolution.hpp>
#include <orosmo/renderer/gpu_timer.hpp>
#include <orosmo/renderer/perf_report.hpp>
#include <orosmo/renderer/pipeline_cache.hpp>
#include <orosmo/renderer/post_effects.hpp>
#include <orosmo/renderer/render_target.hpp>
#include <orosmo/renderer/scene_renderer.hpp>
#include <orosmo/renderer/shader_library.hpp>
#include <orosmo/rhi/device.hpp>
#include <orosmo/ui/debug_tools.hpp>
#include <orosmo/ui/font.hpp>
#include <orosmo/ui/gamepad_navigation.hpp>
#include <orosmo/ui/text_renderer.hpp>
#include <orosmo/ui/ui.hpp>

class Game
{
  public:
    // `headless` (PLAT-04) : aucune fenêtre ; périphérique hors écran, pas de temps fixe, pas d'entrées. Les échecs normaux
    // (pas d'affichage, pas d'OpenGL 4.3, shaders absents) reviennent en `Result`, pas en exception.
    // `framesInFlight` (A61 G, --frames-in-flight) : images en vol du périphérique (rhi::DeviceDesc::framesInFlight).
    static orosmo::core::Result<std::unique_ptr<Game>> create(bool headless = false, int width = 1280, int height = 720,
                                                              orosmo::rhi::Backend backend = orosmo::rhi::Backend::kOpenGL,
                                                              std::uint32_t framesInFlight = orosmo::rhi::kDefaultFramesInFlight);
    ~Game();
    Game(const Game &) = delete;
    Game &operator=(const Game &) = delete;

    orosmo::core::Result<> init();
    void stop();

    void run();

    // TOOL-03: after `frames` rendered frames, save <directory>/scene.png (3D) and ui.png, then close.
    void enableCapture(std::string directory, std::uint32_t frames);
    // --instances N (REN-28) : N objets instanciés ajoutés à la scène par init() ; 0 (défaut) : aucun.
    void setInstanceCount(std::uint32_t count) noexcept { this->instanceCount = count; }
    void setGpuDriven(bool enabled) noexcept { this->gpuDriven = enabled; }
    // --debug-view / --freeze-frustum (REN-35) : appliqués par init().
    void setDebugView(orosmo::renderer::DebugView view, bool freezeFrustum) noexcept
    {
        this->debugView = view;
        this->freezeFrustum = freezeFrustum;
    }
    // --shadows on (REN-06 à 08) : ombres en cascade avec cache (plugin ShadowFeature) ; désactivées par défaut.
    void setShadowsEnabled(bool enabled) noexcept { this->shadowsEnabled = enabled; }
    // --post (REN-17/18) : effets activés par init() ; kNone (défaut) : aucun effet enregistré, scène LDR inchangée.
    void setPostMode(demo::PostMode mode) noexcept { postMode = mode; }
    // --aa (REN-19) : technique activée par init() ; kNone (défaut) : aucun plugin enregistré, image inchangée.
    void setAntiAliasing(orosmo::renderer::AntiAliasingMode mode, bool sceneDepth = false, bool stableClip = false,
                         bool onOutput = false) noexcept
    {
        antiAliasingMode = mode;
        taaSceneDepth = sceneDepth; // TaaSettings::sceneDepth
        taaStableClip = stableClip; // TaaSettings::stableClip, TaauSettings::stableClip
        smaaOnOutput = onOutput;    // SmaaSettings::onOutput
    }
    // --upscale / --render-scale (M10 bis L13) : mode de mise à l'échelle activé par init() et échelle de départ (sans valeur :
    // celle du menu). kBilinear et pas d'échelle (défaut) : rien ne change.
    void setUpscale(demo::UpscaleChoice choice, std::optional<float> renderScale) noexcept
    {
        this->upscaleChoice = choice;
        this->startRenderScale = renderScale;
    }
    // --dof / --motion-blur (REN-20, A162 point 10) : profondeur de champ et flou de mouvement enregistrés et allumés par init(),
    // après le TAA et avant les post-traitements (seulement ceux demandés). Sans valeur (défaut) : aucun effet, image inchangée.
    void setCameraEffects(std::optional<orosmo::renderer::DepthOfFieldSettings> depthOfField, std::optional<float> motionBlur) noexcept
    {
        this->dofSettings = depthOfField;
        this->motionBlurShutter = motionBlur;
    }
    // --dynamic-resolution MS (REN-20) : l'échelle de rendu suit le temps GPU de l'image (budget MS ; minuteries GPU, sinon le temps
    // CPU de l'image) ; elle remplace celle du menu tant qu'elle tourne. Sans valeur (défaut) : rien ne change.
    void setDynamicResolution(std::optional<float> budgetMs) noexcept { this->dynamicBudgetMs = budgetMs; }
    // --lighting / --lights (REN-04) : mode d'éclairage demandé (forward+ : repli sur forward sans compute) et lumières ponctuelles.
    void setLighting(demo::LightingMode mode, std::uint32_t pointLights) noexcept
    {
        this->lightingMode = mode;
        this->pointLightCount = pointLights;
    }
    // --scene mixed (R2D-05, REN-32) : transparents triés et 2D dans le monde en plus de la scène ; défaut : inchangée.
    void setMixedScene(bool enabled) noexcept { mixedScene = enabled; }
    // --scene anim (M6) : personnage skinné animé et foule de mille agents en plus de la scène ; défaut : inchangée.
    void setAnimScene(bool enabled) noexcept { animScene = enabled; }
    // --scene valley | valley-dusk (M15) : paysage à la place de la cour (DemoScene n'est pas créée) ; kNone (défaut) : la cour.
    void setLandscape(demo::SceneLandscape landscape) noexcept { this->landscape = landscape; }
    // REN-39 : ombre des vitres de la scène mêlée (sans valeur : elles ne projettent rien).
    void setTransparentShadow(std::optional<orosmo::renderer::TransparentShadowMode> mode) noexcept { transparentShadow = mode; }
    // --shadow-quality (M8) : réglages passés à ShadowFeature::create (sans valeur : ShadowSettings{}, les défauts du moteur).
    void setShadowSettings(std::optional<orosmo::renderer::ShadowSettings> settings) noexcept { shadowSettings = settings; }
    void setUiMode(demo::UiMode mode) noexcept { uiMode = mode; }
    // --hud (niveau du panneau de performances ; Ctrl+F le change ensuite).
    void setHudLevel(demo::HudLevel level) noexcept { performance.level = level; }
    // --debug-tools / --debug-tab (UI-04, UI-10) : outils de debug ouverts au départ sur cet onglet (F12 ensuite).
    void setDebugTools(bool open, std::string tab)
    {
        initialDebugTools = open;
        initialDebugTab = std::move(tab);
    }
    void setInitialTheme(std::string theme) { initialTheme = std::move(theme); }
    void setInitialTab(std::string tab) { initialTab = std::move(tab); }
    void setCaptureInteraction(std::string hover, std::string click)
    {
        hoverId = std::move(hover);
        clickId = std::move(click);
    }
    void setCaptureFocus(std::string focus) { focusId = std::move(focus); }
    // Cadence d'images (vsync, limite à N FPS, sans limite), changeable à chaud (aussi depuis l'interface complète). Sans fenêtre
    // (--headless) : mémorisée et affichée, sans effet (ni vsync ni limiteur).
    void setFramePacing(orosmo::renderer::FramePacing pacing);
    const orosmo::renderer::FramePacing &framePacing() const noexcept { return pacer.current(); }
    // Minuteries GPU : auto (actives quand le panneau de performances affiche des temps GPU), on, off. Changeable à chaud.
    void setGpuTimings(demo::GpuTimingsMode mode);
    // Dessin direct dans l'image de la fenêtre (Vulkan, G185) ; voir rhi::DeviceDesc::directPresentation.
    void setDirectPresentation(bool enabled);
    // A61 C (--graph-cache on|off) : graphe de passes gardé d'une image à l'autre (SceneRenderer::setRenderGraphCaching).
    void setRenderGraphCaching(bool enabled);
    std::uint64_t graphBuildCount() const noexcept;
    std::uint32_t framesInFlightCount() const noexcept { return this->device ? this->device->framesInFlight() : this->framesInFlight; }
    demo::GpuTimingsMode gpuTimings() const noexcept { return gpuTimingsMode; }
    // Faux si une capture était demandée et n'a pas été faite, ou si une image de la capture a été refusée par le périphérique.
    bool captureSucceeded() const noexcept { return !captureFailed && (captureDirectory.empty() || captureDone); }
    // Sans fenêtre : faux si une image n'a pas pu être commencée ou a été refusée (submit ou scène), avec ou sans capture.
    bool headlessSucceeded() const noexcept { return !headlessFrameFailed; }
    // Temps CPU de chaque image rendue par run() (ms), dans l'ordre : bilan de fin (médiane, première image, maximum).
    // Durée complète de l'image ; `frameWaitTimes` en est la part bloquée dans Device::beginFrame et Device::present (image
    // précédente encore au GPU, vsync). Le travail du processeur est la différence.
    const std::vector<float> &frameTimes() const noexcept { return frameTimesMs; }
    // M10 bis L15 : --perf-report : `frames` images (headless : à la place de --capture-frames ; fenêtre : puis arrêt), relevées par
    // un `renderer::PerfRecorder` (premier quart écarté) ; `writePerfReport` écrit le rapport après `run`.
    void setPerfReport(std::string path, std::uint32_t frames, std::uint32_t warmupFrames, orosmo::renderer::PerfReportInfo info);
    orosmo::core::Result<> writePerfReport();
    const std::vector<float> &frameWaitTimes() const noexcept { return frameWaitMs; }

  private:
    Game(bool headless, int width, int height, orosmo::rhi::Backend backend);
    orosmo::core::Result<> createGraphics();
    void processInput(bool toggleUiJustPressed);
    void update();
    bool beginFrame();
    void render();
    void endFrame();
    void presentFrame(); // Device::present, compté dans l'attente de l'image (vsync)
    void refreshViewSize();
    void applySceneParams();
    void resetCamera();
    orosmo::core::Result<> createUi();
    void warmUp();
    void recordFrameTime(std::chrono::steady_clock::time_point frameStart);
    // Mesures du panneau de performances (4 fois par seconde) : tout ce qui est affiché vient d'ici.
    PerformanceSample samplePerformance() const;
    orosmo::core::Result<> createPostEffects();
    bool loadFullUiTheme(bool reportAsError);
    bool renderUi(orosmo::rhi::CommandEncoder &encoder, const orosmo::rhi::TextureHandle &composedTexture);
    void present(orosmo::rhi::CommandEncoder &encoder, const orosmo::rhi::TextureHandle &composedTexture);
    orosmo::ui::Ui *activeUi() const noexcept; // interface affichée (HUD ou complète), nulle avec --ui off
    bool captureAfterThisFrame() const noexcept;
    orosmo::core::Result<> registerOverlay(); // plugin de rendu : passes « ui » et « present » du graphe de l'image (frame_overlay.hpp)

  private:
    orosmo::platform::Window window;
    // Graphique (RHI) : le périphérique d'abord (détruit en dernier) ; tout le reste le référence.
    std::unique_ptr<orosmo::rhi::Device> device;
    std::unique_ptr<orosmo::renderer::ShaderLibrary> shaders;
    std::unique_ptr<orosmo::renderer::PipelineCache> pipelines;
    std::unique_ptr<orosmo::renderer::SceneRenderer> sceneRenderer;
    std::unique_ptr<orosmo::renderer::CanvasRenderer> canvas;
    demo::FrameOverlay *overlay = nullptr; // possédé par sceneRenderer
    std::unique_ptr<orosmo::renderer::ProfilerGpuTimerFactory> gpuTimers;
    // Image finale (scène puis interface) à la taille de la vue, quand elle ne se compose pas dans le backbuffer (captures, vue
    // étirée) : créée à la première image qui la demande.
    orosmo::renderer::RenderTarget composed;
    demo::FrameComposition composition = demo::FrameComposition::kComposedTarget; // choisie par beginFrame
    orosmo::renderer::RenderTarget uiTarget; // interface à échelle réduite (touches de debug 5 à 8)
    std::unique_ptr<orosmo::rhi::CommandEncoder> frameEncoder;
    orosmo::rhi::TextureHandle backbuffer;
    float uiRenderScale = 1.0f;
    bool uiUpscaling = false;

    // Interface (orosmo::ui) : ordre de déclaration critique !
    // `performance`, `uiState`, `watcher`, `text` et `font` DOIVENT survivre à `hudUi` et `fullUi` (destruction inverse).
    PerformanceStats performance;
    DemoUiState uiState;
    std::unique_ptr<orosmo::core::FileWatcher> watcher;
    std::unique_ptr<orosmo::ui::TextRenderer> text;
    std::unique_ptr<orosmo::ui::TextRendererFont> font;
    std::unique_ptr<orosmo::ui::Ui> hudUi;
    std::unique_ptr<orosmo::ui::Ui> fullUi;
    // Outils de debug du moteur (F12) : console, inspecteurs d'interface et d'entités, profileur. Ils inspectent l'interface
    // affichée et `debugWorld` (déclaré avant eux : il leur survit).
    demo::DebugWorld debugWorld;
    std::unique_ptr<orosmo::ui::debug::DebugTools> debugTools;
    bool initialDebugTools = false;
    std::string initialDebugTab = "widgets";
    void registerConsoleCommands();

    orosmo::renderer::Camera camera;
    CameraController cameraController;
    std::unique_ptr<demo::DemoScene> scene;
    std::unique_ptr<demo::MixedScene> mixed;
    bool mixedScene = false;
    std::unique_ptr<demo::AnimScene> anim;
    bool animScene = false;
    std::unique_ptr<demo::ValleyScene> valley;
    demo::SceneLandscape landscape = demo::SceneLandscape::kNone;
    std::chrono::steady_clock::time_point lastAnimReload{}; // rechargement de la texture : 2 Hz, horloge réelle (comme le FileWatcher)
    std::optional<orosmo::renderer::TransparentShadowMode> transparentShadow;
    std::optional<orosmo::renderer::ShadowSettings> shadowSettings;
    bool stopped = false;

    int requestedWidth = 1280;
    int requestedHeight = 720;
    int viewWidth = 0;
    int viewHeight = 0;
    int pixelWidth = 0; // = viewWidth sauf écran à échelle (DPI) : taille réelle du tampon d'image
    int pixelHeight = 0;
    orosmo::rhi::Backend selectedBackend = orosmo::rhi::Backend::kOpenGL;
    demo::UiMode uiMode = demo::UiMode::kHud;
    std::string initialTheme = "dark";
    std::string initialTab = "scene";
    std::uint32_t instanceCount = 0;
    bool gpuDriven = false;
    orosmo::renderer::DebugView debugView = orosmo::renderer::DebugView::kNone;
    bool freezeFrustum = false;
    bool shadowsEnabled = false;
    demo::PostMode postMode = demo::PostMode::kNone;
    orosmo::renderer::PostEffects post; // effets possédés par sceneRenderer
    orosmo::renderer::AntiAliasingMode antiAliasingMode = orosmo::renderer::AntiAliasingMode::kNone;
    bool taaSceneDepth = false;
    bool taaStableClip = false;
    bool smaaOnOutput = false;
    demo::UpscaleChoice upscaleChoice = demo::UpscaleChoice::kBilinear;
    std::optional<float> startRenderScale;
    orosmo::renderer::AntiAliasing antiAliasing; // plugins possédés par sceneRenderer
    std::optional<orosmo::renderer::DepthOfFieldSettings> dofSettings; // REN-20 : --dof
    std::optional<float> motionBlurShutter;                            // REN-20 : --motion-blur
    orosmo::renderer::CameraEffects cameraEffects;                     // possédés par sceneRenderer (nuls sans option)
    std::optional<float> dynamicBudgetMs;                              // REN-20 : --dynamic-resolution
    std::optional<orosmo::renderer::DynamicResolution> dynamicResolution;
    orosmo::core::Result<> createCameraEffects(const std::shared_ptr<orosmo::renderer::PostContext> &context);
    demo::LightingMode lightingMode = demo::LightingMode::kForward;
    std::uint32_t pointLightCount = 0;
    std::string hoverId;
    std::string clickId;
    std::string focusId;
    // UI-09 : manettes lues à chaque image, traduites en navigation de l'interface complète.
    orosmo::platform::Gamepads gamepads;
    orosmo::ui::GamepadNavigator gamepadNavigator;
    bool gamepadStartHeld = false; // front montant de Start
    std::string captureDirectory;
    std::uint32_t captureFrames = 0;
    std::uint32_t renderedFrames = 0;
    bool captureDone = false;
    bool manualCapturePending = false;
    bool headlessFrameFailed = false;
    bool captureFailed = false;
    std::optional<orosmo::core::Error> sceneError;
    bool uiFailed = false;
    bool headless = false;
    std::uint32_t framesInFlight = orosmo::rhi::kDefaultFramesInFlight;
    std::vector<float> frameTimesMs;
    std::unique_ptr<orosmo::renderer::PerfRecorder> perfRecorder; // M10 bis L15 : nul sans --perf-report
    bool perfInterrupted = false;    // une image refusée pendant la mesure : pas de rapport
    bool lastFrameSubmitted = true;  // dernière image soumise et dessinée sans erreur (endFrame)
    int perfWidth = 0;               // taille de la dernière image relevée par le rapport
    int perfHeight = 0;
    std::string perfReportPath;
    std::uint32_t perfFrames = 0;
    orosmo::renderer::PerfReportInfo perfInfo;
    std::vector<float> frameWaitMs;
    std::chrono::steady_clock::duration frameWait{}; // attente de l'image en cours (beginFrame + present du périphérique)
    std::chrono::steady_clock::duration captureTime{}; // écriture des PNG de l'image en cours (exclue de son temps)
    std::optional<std::chrono::steady_clock::time_point> lastFrameStart; // intervalle entre images (FPS du panneau)
    orosmo::renderer::FramePacer pacer; // reliée à Device::setVSync et Window::setMaxFPS (fenêtre seulement)
    demo::GpuTimingsMode gpuTimingsMode = demo::GpuTimingsMode::kAuto;
    void applyGpuTimings();
    // Clés du Profiler des mesures de la boucle, calculées une fois (createGraphics) : aucune chaîne ni recherche par image.
    orosmo::core::Profiler::Key keyRender, keyUpdate, keyRecordScene, keyGraph, keySubmit, keySwapBuffers;
    bool forwardPlusActive = false;
    orosmo::renderer::ShadowFeature *shadowFeature = nullptr; // possédé par sceneRenderer (--shadows on)
};
