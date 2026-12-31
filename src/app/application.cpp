// Façade d'application (A75.1, reste d'A75.9 ; A79 lot L13) : voir include/orosmo/app/application.hpp.
#include <orosmo/app/application.hpp>
#include <orosmo/app/module.hpp>

#include "application_lightmaps.hpp"

#include <orosmo/anim/animated_model.hpp>
#include <orosmo/assets/model.hpp>
#include <orosmo/assets/model_loader.hpp>
#include <orosmo/renderer/mesh_pool.hpp>
#include <orosmo/core/log.hpp>
#include <orosmo/core/parse.hpp>
#include <orosmo/core/paths.hpp>
#include <orosmo/core/profiler.hpp>
#include <orosmo/core/system.hpp>
#include <orosmo/platform/window.hpp>
#include <orosmo/renderer/baked_lighting.hpp>
#include <orosmo/renderer/canvas_renderer.hpp>
#include <orosmo/renderer/draw_list.hpp>
#include <orosmo/renderer/fsr1.hpp>
#include <orosmo/renderer/gi_feature.hpp>
#include <orosmo/renderer/gpu_timer.hpp>
#include <orosmo/renderer/perf_report.hpp>
#include <orosmo/renderer/lightmap_feature.hpp>
#include <orosmo/renderer/post_effects.hpp>
#include <orosmo/renderer/render_target.hpp>
#include <orosmo/renderer/scene_renderer.hpp>
#include <orosmo/renderer/shadow_feature.hpp>
#include <orosmo/renderer/ssr.hpp>
#include <orosmo/renderer/taau.hpp>
#include <orosmo/platform/gamepad.hpp>
#include <orosmo/ui/gamepad_navigation.hpp>
#include <orosmo/ui/debug_tools.hpp>
#include <orosmo/ui/font.hpp>
#include <orosmo/ui/text_renderer.hpp>
#include <orosmo/ui/ui.hpp>
#include <orosmo/ui/window_input.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <sstream>
#include <vector>
#include <string>
#include <system_error>
#include <utility>

namespace fs = std::filesystem;

namespace orosmo::app
{

namespace
{

using core::ErrorCode;
using core::makeError;

const char *backendName(rhi::Backend backend) noexcept
{
    switch (backend)
    {
        case rhi::Backend::kVulkan:
            return "Vulkan";
        case rhi::Backend::kOpenGL:
            return "OpenGL";
        case rhi::Backend::kMetal:
            return "Metal";
    }
    return "unknown";
}

std::optional<std::uint32_t> parseUint(std::string_view text)
{
    std::uint32_t value = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc() || end != text.data() + text.size())
        return std::nullopt;
    return value;
}

fs::path defaultResourceDirectory()
{
    std::error_code ec;
    return fs::is_directory(fs::path("res") / "shader" / "rhi", ec) ? fs::path("res") : fs::path(".");
}

// API-26 : dossier du cache SPIR-V sur disque ; vide : en mémoire seulement (ApplicationSettings::shaderCache).
fs::path shaderCacheDirectory(const ApplicationSettings &settings)
{
    if (!settings.shaderCache)
        return {};
    if (!settings.shaderCacheDirectory.empty())
        return settings.shaderCacheDirectory;
    if (const char *dir = std::getenv("OROSMO_SHADER_CACHE_DIR"); dir != nullptr && *dir != '\0')
        return fs::path(dir);
    const fs::path base = core::system::userDataDirectory();
    return base.empty() ? base : base / "Orosmo" / "shader_cache";
}

// REN-20 : nombres séparés par des virgules (--dof 8,2.8,50), lus sans la locale ; vide si l'un d'eux ne se lit pas.
std::vector<float> parseFloatList(std::string_view text)
{
    std::vector<float> values;
    while (true)
    {
        const std::size_t comma = text.find(',');
        const auto value = core::parseFloat(text.substr(0, comma));
        if (!value)
            return {};
        values.push_back(*value);
        if (comma == std::string_view::npos)
            return values;
        text.remove_prefix(comma + 1);
    }
}

} // namespace

// ── Effets de caméra et mise à l'échelle (REN-20) ───────────────────────────────

core::Result<renderer::DepthOfFieldSettings> depthOfFieldSettings(float focusDistance, float aperture, float focalLength)
{
    if (!std::isfinite(focusDistance) || focusDistance <= 0.0f)
        return makeError(ErrorCode::kInvalidArgument,
                         "depth of field: the focus distance is more than 0 metres, not " + std::to_string(focusDistance));
    if (!std::isfinite(aperture) || aperture < kMinAperture || aperture > kMaxAperture)
        return makeError(ErrorCode::kInvalidArgument,
                         "depth of field: the aperture (f-stop) is from 0.7 to 32, not " + std::to_string(aperture));
    if (!std::isfinite(focalLength) || (focalLength != 0.0f && (focalLength < 1.0f || focalLength > kMaxFocalLength)))
        return makeError(ErrorCode::kInvalidArgument,
                         "depth of field: the focal length is 0 (from the field of view) or from 1 to 1000 mm, not " +
                             std::to_string(focalLength));
    renderer::DepthOfFieldSettings settings;
    settings.focusDistance = focusDistance;
    settings.aperture = aperture;
    settings.focalLength = focalLength;
    return settings;
}

core::Result<renderer::MotionBlurSettings> motionBlurSettings(float intensity)
{
    if (!std::isfinite(intensity) || intensity < 0.0f || intensity > 1.0f)
        return makeError(ErrorCode::kInvalidArgument, "motion blur: the intensity is from 0 to 1, not " + std::to_string(intensity));
    renderer::MotionBlurSettings settings;
    settings.shutter = intensity;
    return settings;
}

core::Result<renderer::DynamicResolutionSettings> dynamicResolutionSettings(float targetFrameTimeMs, float minScale)
{
    if (!std::isfinite(targetFrameTimeMs) || targetFrameTimeMs <= 0.0f || targetFrameTimeMs > kMaxFrameBudgetMs)
        return makeError(ErrorCode::kInvalidArgument, "dynamic resolution: the frame budget is more than 0 and at most 1000 ms, not " +
                                                          std::to_string(targetFrameTimeMs));
    if (!std::isfinite(minScale) || minScale < kMinRenderScale || minScale > 1.0f)
        return makeError(ErrorCode::kInvalidArgument,
                         "dynamic resolution: the smallest scale is from 0.25 to 1, not " + std::to_string(minScale));
    renderer::DynamicResolutionSettings settings;
    settings.targetFrameTimeMs = targetFrameTimeMs;
    settings.minScale = minScale;
    return settings;
}

core::Result<> checkRenderScale(float renderScale)
{
    if (!std::isfinite(renderScale) || renderScale < kMinRenderScale || renderScale > 1.0f)
        return makeError(ErrorCode::kInvalidArgument, "render scale: from 0.25 to 1, not " + std::to_string(renderScale));
    return {};
}

// ── Ligne de commande ───────────────────────────────────────────────────────────

core::Result<bool> parseArguments(ApplicationSettings &settings, int argc, const char *const *argv)
{
    for (int i = 1; i < argc; ++i)
    {
        const std::string_view arg = argv[i];
        const auto value = [&]() -> core::Result<std::string_view>
        {
            if (i + 1 >= argc)
                return makeError(ErrorCode::kInvalidArgument, "missing value for " + std::string(arg));
            return std::string_view(argv[++i]);
        };
        const auto positive = [&]() -> core::Result<std::uint32_t>
        {
            auto text = value();
            if (!text)
                return std::unexpected(text.error());
            const auto parsed = parseUint(*text);
            if (!parsed || *parsed == 0)
                return makeError(ErrorCode::kInvalidArgument,
                                 "invalid value for " + std::string(arg) + " (expected a positive integer): " + std::string(*text));
            return *parsed;
        };
        if (arg == "--help" || arg == "-h")
            return false;
        if (arg == "--headless")
            settings.headless = true;
        else if (arg == "--strict-backend")
            settings.backendFallback = false;
        else if (arg == "--api")
        {
            auto text = value();
            if (!text)
                return std::unexpected(text.error());
            if (*text == "vulkan")
                settings.backend = rhi::Backend::kVulkan;
            else if (*text == "opengl")
                settings.backend = rhi::Backend::kOpenGL;
            else if (*text == "metal")
                settings.backend = rhi::Backend::kMetal;
            else
                return makeError(ErrorCode::kInvalidArgument, "invalid value for --api (vulkan, opengl or metal): " + std::string(*text));
        }
        else if (arg == "--size")
        {
            auto text = value();
            if (!text)
                return std::unexpected(text.error());
            const std::size_t x = text->find('x');
            const auto w = x == std::string_view::npos ? std::nullopt : parseUint(text->substr(0, x));
            const auto h = x == std::string_view::npos ? std::nullopt : parseUint(text->substr(x + 1));
            if (!w || !h || *w == 0 || *h == 0 || *w > 16384 || *h > 16384)
                return makeError(ErrorCode::kInvalidArgument, "invalid value for --size (expected WxH): " + std::string(*text));
            settings.width = static_cast<int>(*w);
            settings.height = static_cast<int>(*h);
        }
        else if (arg == "--frames")
        {
            auto n = positive();
            if (!n)
                return std::unexpected(n.error());
            settings.frames = *n;
        }
        else if (arg == "--capture-frames")
        {
            auto n = positive();
            if (!n)
                return std::unexpected(n.error());
            settings.captureFrames = *n;
        }
        else if (arg == "--bake-lighting")
            settings.bakeLighting = true;
        else if (arg == "--bake-quality")
        {
            auto text = value();
            if (!text)
                return std::unexpected(text.error());
            settings.bakeQualityGiven = true; // M10 L7c-7 : la qualité des lightmaps suit l'option
            if (*text == "low")
                settings.bakeQuality = BakeQuality::kLow;
            else if (*text == "medium")
                settings.bakeQuality = BakeQuality::kMedium;
            else if (*text == "high")
                settings.bakeQuality = BakeQuality::kHigh;
            else
                return makeError(ErrorCode::kInvalidArgument,
                                 "invalid value for --bake-quality (low, medium or high): " + std::string(*text));
        }
        else if (arg == "--lightmapper") // M10 bis L14
        {
            auto text = value();
            if (!text)
                return std::unexpected(text.error());
            if (*text == "cpu")
                settings.lightmapper = renderer::Lightmapper::kCpu;
            else if (*text == "gpu")
                settings.lightmapper = renderer::Lightmapper::kGpu;
            else if (*text == "auto")
                settings.lightmapper = renderer::Lightmapper::kAuto;
            else
                return makeError(ErrorCode::kInvalidArgument, "invalid value for --lightmapper (cpu, gpu or auto): " + std::string(*text));
        }
        else if (arg == "--perf-report") // M10 bis L15
        {
            auto text = value();
            if (!text)
                return std::unexpected(text.error());
            if (text->empty())
                return makeError(ErrorCode::kInvalidArgument, "invalid value for --perf-report: empty file name");
            std::error_code ec;
            const fs::path absolute = fs::absolute(fs::path(*text), ec);
            settings.perfReport = ec ? fs::path(*text) : absolute;
        }
        else if (arg == "--dof") // REN-20 : D,N[,F]
        {
            auto text = value();
            if (!text)
                return std::unexpected(text.error());
            const std::vector<float> numbers = parseFloatList(*text);
            if (numbers.size() < 2 || numbers.size() > 3)
                return makeError(ErrorCode::kInvalidArgument,
                                 "invalid value for --dof (expected distance,aperture[,focal length], e.g. 8,2.8 or 8,2.8,50): " +
                                     std::string(*text));
            auto dof = depthOfFieldSettings(numbers[0], numbers[1], numbers.size() == 3 ? numbers[2] : 0.0f);
            if (!dof)
                return makeError(ErrorCode::kInvalidArgument, "invalid value for --dof: " + dof.error().message);
            settings.depthOfField = *dof;
        }
        else if (arg == "--motion-blur" || arg == "--dynamic-resolution" || arg == "--render-scale") // REN-20
        {
            auto text = value();
            if (!text)
                return std::unexpected(text.error());
            const auto number = core::parseFloat(*text);
            core::Result<> checked = number ? core::Result<>() : makeError(ErrorCode::kInvalidArgument, "not a number");
            if (checked && arg == "--motion-blur")
                checked = motionBlurSettings(*number).transform([](const renderer::MotionBlurSettings &) {});
            else if (checked && arg == "--dynamic-resolution")
                checked = dynamicResolutionSettings(*number).transform([](const renderer::DynamicResolutionSettings &) {});
            else if (checked)
                checked = checkRenderScale(*number);
            if (!checked)
                return makeError(ErrorCode::kInvalidArgument,
                                 "invalid value for " + std::string(arg) + " (" + checked.error().message + "): " + std::string(*text));
            (arg == "--motion-blur"          ? settings.motionBlur
             : arg == "--dynamic-resolution" ? settings.dynamicResolution
                                             : settings.renderScale) = *number;
        }
        else if (arg == "--upscale") // REN-20
        {
            auto text = value();
            if (!text)
                return std::unexpected(text.error());
            if (*text == "bilinear")
                settings.upscaler = Upscaler::kBilinear;
            else if (*text == "fsr1")
                settings.upscaler = Upscaler::kFsr1;
            else if (*text == "taau")
                settings.upscaler = Upscaler::kTaau;
            else
                return makeError(ErrorCode::kInvalidArgument,
                                 "invalid value for --upscale (bilinear, fsr1 or taau): " + std::string(*text));
        }
        else if (arg == "--capture")
        {
            auto text = value();
            if (!text)
                return std::unexpected(text.error());
            std::error_code ec;
            const fs::path absolute = fs::absolute(fs::path(*text), ec);
            settings.captureDirectory = ec ? fs::path(*text) : absolute;
        }
        else
            return makeError(ErrorCode::kInvalidArgument, "unknown option: " + std::string(arg));
    }
    return true;
}

std::string usage(std::string_view program)
{
    std::ostringstream out;
    out << "Usage: " << program
        << " [--api vulkan|opengl] [--strict-backend] [--headless] [--size WxH] [--frames N] [--capture DIR] [--capture-frames N]"
           " [--bake-lighting] [--bake-quality low|medium|high] [--lightmapper cpu|gpu|auto] [--perf-report FILE]\n"
           "       [--dof D,N[,F]] [--motion-blur S] [--dynamic-resolution MS] [--upscale bilinear|fsr1|taau] [--render-scale S] [--help]\n"
           "  --api             graphics API (default: Vulkan, falling back to OpenGL if it cannot start)\n"
           "  --strict-backend  no fallback: fail if the requested API cannot start\n"
           "  --headless        no window (off-screen rendering; a GPU is still needed)\n"
           "  --frames N        stop after N frames\n"
           "  --capture DIR     after --capture-frames frames (default 3), write DIR/scene.png and DIR/ui.png, then stop\n"
           "  --bake-lighting   bake the global illumination of the scene into its baked lighting file, then stop\n"
           "  --bake-quality Q  bounces and capture size of the bake: low (2, 16), medium (4, 32, default), high (8, 64);\n"
           "                    lightmaps: low = Preview, medium = Medium, high = High\n"
           "  --lightmapper L   lightmap baker: cpu (default: same bytes on every platform), gpu (compute shader, close to\n"
           "                    the CPU result but not the same bytes; falls back to the CPU), auto (the GPU if it can)\n"
           "  --perf-report F   when the loop stops, write a JSON performance report to F (CPU and GPU time of each pass,\n"
           "                    frame time, draw calls, memory by category); the first 60 frames are not measured; GPU timers on\n"
           "  --dof D,N[,F]     depth of field: focus distance D (metres), aperture N (f-stop, 0.7 to 32), focal length F (mm,\n"
           "                    1 to 1000; absent: from the field of view of the camera); wins over the program's setting\n"
           "  --motion-blur S   motion blur of the moving objects, intensity S from 0 to 1 (fraction of the frame the shutter is\n"
           "                    open: 0.5 = 180 degrees); wins over the program's setting\n"
           "  --dynamic-resolution MS  the render scale follows the GPU time of a frame to stay within MS milliseconds\n"
           "                    (scale 0.5 to 1); wins over the program's setting\n"
           "  --upscale U       how the scene rendered below the output size is brought back: bilinear (default), fsr1 (AMD\n"
           "                    FSR1) or taau (temporal upsampling, also anti-aliases at scale 1)\n"
           "  --render-scale S  render the scene at S times the output size (0.25 to 1)\n";
    return out.str();
}

renderer::GiBakeSettings bakeSettings(BakeQuality quality)
{
    renderer::GiBakeSettings settings;
    if (quality == BakeQuality::kLow)
    {
        settings.bounces = 2;
        settings.captureResolution = 16;
    }
    else if (quality == BakeQuality::kHigh)
    {
        settings.bounces = 8;
        settings.captureResolution = 64;
    }
    return settings;
}

renderer::LightmapQuality lightmapQuality(BakeQuality quality) noexcept
{
    return quality == BakeQuality::kLow    ? renderer::LightmapQuality::kPreview
           : quality == BakeQuality::kHigh ? renderer::LightmapQuality::kHigh
                                           : renderer::LightmapQuality::kMedium;
}

// M10 L7d : chemin d'une lumière (keyframed bake), parcouru à vitesse constante.
core::Result<> BakedLightPath::validate() const
{
    if (points.size() < 2)
        return makeError(ErrorCode::kInvalidArgument, "baked light path: 2 points at least");
    double length = 0.0;
    for (std::size_t i = 0; i < points.size(); ++i)
    {
        if (!std::isfinite(points[i].x) || !std::isfinite(points[i].y) || !std::isfinite(points[i].z))
            return makeError(ErrorCode::kInvalidArgument, "baked light path: point " + std::to_string(i) + " is not finite");
        if (i > 0)
            length += glm::length(points[i] - points[i - 1]);
    }
    if (!(length > 0.0) || !std::isfinite(length))
        return makeError(ErrorCode::kInvalidArgument, "baked light path: the path has no length");
    if (keyframes < 2 || keyframes > renderer::kMaxBakedKeyframes)
        return makeError(ErrorCode::kInvalidArgument, "baked light path: 2 to " + std::to_string(renderer::kMaxBakedKeyframes) +
                                                          " keyframes, not " + std::to_string(keyframes));
    return {};
}

core::DVec3 BakedLightPath::positionAt(double t) const noexcept { return pathPosition(points, t); }

core::DVec3 pathPosition(std::span<const core::DVec3> points, double t) noexcept
{
    if (points.empty())
        return core::DVec3(0.0);
    double length = 0.0;
    for (std::size_t i = 1; i < points.size(); ++i)
        length += glm::length(points[i] - points[i - 1]);
    if (!(length > 0.0) || !std::isfinite(length) || std::isnan(t))
        return points.front();
    double left = std::clamp(t, 0.0, 1.0) * length;
    for (std::size_t i = 1; i < points.size(); ++i)
    {
        const double segment = glm::length(points[i] - points[i - 1]);
        if (left <= segment && segment > 0.0)
            return points[i - 1] + (points[i] - points[i - 1]) * (left / segment);
        left -= segment;
    }
    return points.back();
}

// ── Application ────────────────────────────────────────────────────────────────

struct Application::Impl
{
    ApplicationSettings settings;
    fs::path resourceDirectory;

    std::unique_ptr<platform::Window> window;
    std::unique_ptr<rhi::Device> device;
    rhi::Backend backend = rhi::Backend::kOpenGL;
    bool fellBack = false;

    std::unique_ptr<renderer::RenderContext> context;
    std::unique_ptr<renderer::SceneRenderer> scene;
    std::unique_ptr<renderer::CanvasRenderer> canvas;
    renderer::ShadowFeature *shadows = nullptr;
    // API-40 : bloom (créé la première fois qu'il sert ; avec `hdr`, à la création, avant le tonemapping).
    std::shared_ptr<renderer::PostContext> post;
    renderer::BloomFeature *bloom = nullptr;
    renderer::TonemapFeature *bloomTonemap = nullptr; // sans `hdr` : retour en [0, 1] sans changer les couleurs
    renderer::TonemapFeature *hdrTonemap = nullptr;   // avec `hdr` : celui de la création (refait après le bloom)
    BloomMode bloomMode = BloomMode::kOff;
    bool bloomOn = false;
    renderer::SsrFeature *ssr = nullptr; // M10 L3 : réflexions écran (`enableReflections`)
    renderer::GiFeature *gi = nullptr;   // M10 L6 : éclairage global par sondes (`enableGlobalIllumination`)
    // REN-20 (A162 point 10) : effets de caméra (après les réflexions, avant le bloom et le tonemapping), mise à l'échelle choisie
    // (`setUpscaler`) et résolution dynamique (minuteries GPU, ou temps CPU de l'image sans horodatages).
    renderer::DepthOfFieldFeature *dof = nullptr;
    renderer::MotionBlurFeature *motionBlur = nullptr;
    Upscaler upscaler = Upscaler::kBilinear;
    float renderScale = 1.0f;
    bool fsr1Made = false;
    bool taauMade = false;
    std::optional<renderer::DynamicResolution> dynamic;
    bool restoreScale = false; // résolution dynamique éteinte : l'échelle de `setUpscaler` revient à la prochaine image
    std::unique_ptr<assets::ModelLoader> loader;
    renderer::MeshPool meshPool; // G1464 : sommets et index communs des formes de même topologie (`addMesh`)
    SceneResources resources;
    // G1295 : maillages dont les programmes imposés suivent les définitions de la scène (`followSceneDefines`), et la révision de
    // ces définitions (`SceneRenderer::revision`) pour laquelle ils sont à jour (0 : jamais vue). Chacun garde les programmes que
    // l'application lui a posés (ou trouvés à l'inscription, ou la variante avec lightmap posée par `applySceneLightmaps`) : seul
    // celui qui est encore en place, le même objet, est remplacé ; un programme posé depuis par quelqu'un d'autre (matériau, verre,
    // `Mesh::setProgram`) est laissé tel quel, même s'il est la variante des définitions courantes (revue de la PR #170).
    struct Follower
    {
        core::Handle<renderer::Mesh> mesh;
        std::weak_ptr<renderer::ShaderProgram> program;
        std::weak_ptr<renderer::ShaderProgram> instanced;
        std::weak_ptr<renderer::ShaderProgram> lightmap;
    };
    std::vector<Follower> followers;
    std::uint64_t followedRevision = 0;
    std::unique_ptr<sim::Simulation> simulation;
    std::unique_ptr<SceneRenderSystem> system;
    // M10 L7 : cuisson en cours (`bakeLighting`) ; après `system` (ses lumières) et `scene` (l'éclairage global) : détruite avant.
    std::optional<renderer::GiBake> bake;
    std::filesystem::path bakeFile;
    std::chrono::steady_clock::time_point bakeStarted{};
    std::uint32_t bakeFrames = 0;
    bool bakeOk = true;
    bool bakeAttempted = false;
    // M10 L7c-7 : lightmaps (application_lightmaps.hpp) : géométrie gardée des maillages à UV2, réglages donnés, cuisson préparée
    // au début de `bakeLighting` (faite à la fin), plugin du rendu (créé au premier chargement qui en a).
    detail::LightmapGeometries lightmapGeometries;
    std::optional<renderer::LightmapSettings> lightmapSettings;
    std::unique_ptr<detail::LightmapBakeJob> lightmapJob;
    renderer::LightmapFeature *lightmaps = nullptr;
    // M10 L7d : keyframed bake en cours (`bakeLighting(file, settings, path)`) : keyframe cuite (ou à cuire), images à attendre
    // après avoir posé la lumière, réglages et fichier déclaré (chaque keyframe va dans `bakedKeyframePath(bakeBase, k)`).
    std::optional<BakedLightPath> bakePath;
    std::uint32_t bakeKeyframe = 0;
    std::uint32_t bakeSettle = 0;
    renderer::GiBakeSettings bakePathSettings{};
    std::filesystem::path bakeBase;
    // M10 L7d : keyframes chargées (`loadBakedLighting(file, keyframes)`), sondes de reflet qui les reçoivent, position sur le
    // chemin, blend courant (réutilisé), t déjà envoyé au plugin.
    std::vector<renderer::BakedLighting> keyframes;
    std::vector<renderer::GiFeature::ReflectionProbeId> keyframeProbes;
    renderer::BakedLighting blended;
    float blendT = 0.0f;
    bool blendDirty = false;
    bool giDynamic = true; // l'éclairage global a été demandé avec des captures (sinon : données cuites seulement)
    // M10 L9 : minuteries GPU des passes (`settings.gpuTimings`), installées dans le Profiler ; nulles sans horodatages.
    std::unique_ptr<renderer::ProfilerGpuTimerFactory> gpuTimers;
    // M10 bis L15 : relevé de --perf-report (nul sans rapport demandé) ; écrit à l'arrêt s'il a changé depuis la dernière écriture.
    std::unique_ptr<renderer::PerfRecorder> perf;
    bool perfPending = true; // mesures pas encore écrites (vrai au départ : un arrêt avant la première image écrit un rapport vide)

    std::unique_ptr<ui::TextRenderer> text;
    std::unique_ptr<ui::TextRendererFont> font;
    std::unique_ptr<ui::Ui> ui;
    std::optional<GameModule> game;
    std::unique_ptr<ViewHost> views; // après le jeu et l'interface : détruit avant eux
    struct Overlay
    {
        std::unique_ptr<ui::Ui> ui;
        std::unique_ptr<ViewHost> host; // détruit avant son `ui`
    };
    std::vector<std::unique_ptr<Overlay>> overlays;    // par pointeur : un retrait ne réaffecte aucune couche
    bool walkingOverlays = false;                      // parcours en cours : ni ajout ni retrait
    std::unique_ptr<ui::debug::DebugTools> debugTools; // API-25 : outils de debug (F12), avant l'interface et le monde

    renderer::RenderTarget composed;
    bool outputInWindow = false;    // G1346 : dernière image dessinée droit dans la fenêtre, `composed` pas écrite
    renderer::RenderTarget resized; // image en cours à une nouvelle taille : devient `composed` si elle réussit (revue PR #37)
    renderer::Camera camera;
    core::SteadyClock steadyClock;
    std::optional<core::FrameTimer> timer;

    // M11 : modules démarrés, dans l'ordre. Leurs rappels partent avec ceux du programme, avant le jeu, l'interface et le périphérique.
    std::vector<std::unique_ptr<ModuleContext>> modules;
    std::shared_ptr<UpdateCallback> onUpdate;
    // Par pointeur partagé : l'appelant en tient une référence, un rappel peut se remplacer sans se détruire en cours d'appel,
    // et son état (lambda `mutable`) reste d'une image à l'autre.
    std::shared_ptr<UiCallback> onUi;
    std::shared_ptr<UpdateCallback> onFrameStart;
    std::shared_ptr<std::function<void(Application &)>> onExit;
    platform::Gamepads gamepads;
    bool gamepadNavigation = false;
    ui::GamepadNavigator gamepadNavigator;
    RenderCallback onRender;

    bool quit = false;
    bool paused = false;
    bool animationsPaused = false;
    bool captureOk = true;
    bool captureAttempted = false; // la capture demandée a été tentée (réussie ou non)
    std::uint64_t frame = 0;
    rhi::Extent2D outputSize{};

    ~Impl()
    {
        // Ordre explicite : rien ne doit survivre au périphérique ni à ce qu'il référence.
        if (device)
            device->waitIdle();
        // Les rappels d'abord : leurs captures peuvent tenir des ressources du périphérique.
        for (const auto &module : modules)
        {
            module->onUpdate_ = nullptr;
            module->onRender_ = nullptr;
            module->onExit_ = nullptr;
        }
        onRender = nullptr;
        onFrameStart = nullptr;
        onExit = nullptr;
        onUi = nullptr;
        onUpdate = nullptr;
        debugTools.reset(); // tient la police et regarde le monde et l'interface
        overlays.clear();
        views.reset(); // l'arbre de la vue part avant la bibliothèque de jeu qui a pu le construire
        game.reset();  // retire ses actions de l'interface et ses systèmes de la simulation
        ui.reset();
        font.reset();
        text.reset();
        if (gpuTimers) // M10 L9 : mesures en attente abandonnées (leurs pools sont au périphérique), fournisseur retiré
        {
            core::Profiler::ClearGpuQueries();
            if (core::Profiler::GetGpuTimerFactory() == gpuTimers.get())
                core::Profiler::SetGpuTimerFactory(nullptr);
            gpuTimers.reset();
        }
        bake.reset(); // M10 L7 : rend ses réglages à l'éclairage global et leur état aux lumières
        bakePath.reset();
        system.reset(); // retire ses casters du plugin d'ombres
        resources.animatedModels.clear();
        resources.meshes.clear();
        loader.reset();
        resized.reset();
        composed.reset();
        canvas.reset();
        bloom = nullptr;
        bloomTonemap = hdrTonemap = nullptr;
        ssr = nullptr;
        gi = nullptr;
        dof = nullptr;
        motionBlur = nullptr;
        dynamic.reset(); // ses minuteries sont au périphérique
        scene.reset();   // ses effets tiennent `post` aussi
        post.reset();    // API-40 : avant le contexte et le périphérique
        simulation.reset();
        context.reset();
        device.reset();
        window.reset();
    }

    core::Result<> createDevice(rhi::Backend wanted)
    {
        rhi::DeviceDesc desc;
        desc.backend = wanted;
        desc.validation = settings.validation;
        desc.syncValidation = settings.syncValidation;
        desc.threadValidation =
            settings.headless; // en fenêtre, trop chère pour jouer (G1374) ; les contrôles et captures sont sans fenêtre
        desc.vsync = settings.vsync;
        desc.enableRayQuery = settings.hardwareRayTracing || std::ranges::any_of(projectModules(), &ModuleEntry::rayQuery);
        desc.appName = settings.title;
        if (settings.headless)
        {
            desc.surface.size = {static_cast<std::uint32_t>(settings.width), static_cast<std::uint32_t>(settings.height)};
        }
        else
        {
            window = settings.windowed ? std::make_unique<platform::Window>(settings.title, settings.width, settings.height,
                                                                            platform::WindowState::kWindowed)
                                       : std::make_unique<platform::Window>(settings.title, settings.width, settings.height);
            if (auto opened = window->init([&] { (void)rhi::prepareWindowHints(desc); }); !opened)
            {
                window.reset();
                return makeError(ErrorCode::kUnsupported, std::string("window: ") + opened.error().message +
                                                              " (no display? --headless renders off-screen; on Linux without X: xvfb-run)");
            }
            desc.surface.nativeWindow = window->getWindow();
        }
        auto created = settings.createDevice ? settings.createDevice(desc) : rhi::createDevice(desc);
        if (!created)
        {
            if (window)
                window->close();
            window.reset();
            return makeError(created.error().code, std::string(backendName(wanted)) + " device: " + created.error().message);
        }
        device = std::move(*created);
        backend = wanted;
        return {};
    }

    core::Result<> createGraphics()
    {
        auto first = createDevice(settings.backend);
        if (!first)
        {
            if (settings.backend != rhi::Backend::kVulkan || !settings.backendFallback)
                return first;
            LOG_WARNING("Vulkan cannot start (", first.error().message, "); falling back to OpenGL");
            if (auto second = createDevice(rhi::Backend::kOpenGL); !second)
                return makeError(second.error().code, first.error().message + "; fallback: " + second.error().message);
            fellBack = true;
        }
        LOG_INFO("Graphics device: ", backendName(backend), " ", device->capabilities().deviceName);

        renderer::ShaderLibraryConfig shaderConfig;
        shaderConfig.cacheDirectory = shaderCacheDirectory(settings);
        const fs::path shaderDirectory = settings.shaderDirectory.empty() ? resourceDirectory / "shader" / "rhi" : settings.shaderDirectory;
        // M11 : un shader rangé ailleurs (addon) inclut ceux du moteur ; un fichier du même dossier passe toujours d'abord.
        shaderConfig.includeRoots = {shaderDirectory, shaderDirectory.parent_path() / "include"};
        context = renderer::RenderContext::create(*device, shaderDirectory, std::move(shaderConfig));
        auto createdScene = renderer::SceneRenderer::create(*context);
        if (!createdScene)
            return makeError(createdScene.error().code, "scene renderer: " + createdScene.error().message);
        scene = std::move(*createdScene);
        auto createdCanvas = renderer::CanvasRenderer::create(*context);
        if (!createdCanvas)
            return makeError(createdCanvas.error().code, "2D renderer: " + createdCanvas.error().message);
        canvas = std::move(*createdCanvas);

        if (settings.shadows)
        {
            auto feature = renderer::ShadowFeature::create(*context);
            if (!feature)
                return makeError(feature.error().code, "shadows: " + feature.error().message);
            auto added = scene->addFeature(std::move(*feature));
            if (!added)
                return makeError(added.error().code, "shadows: " + added.error().message);
            shadows = static_cast<renderer::ShadowFeature *>(*added);
        }
        if (settings.hdr)
        {
            if (auto format = scene->setSceneColorFormat(rhi::Format::kRGBA16Float); !format)
                return makeError(format.error().code, "HDR: " + format.error().message);
            auto made = renderer::PostContext::create(*context);
            if (!made)
                return makeError(made.error().code, "tonemapping: " + made.error().message);
            post = std::move(*made);
            auto tonemap = renderer::TonemapFeature::create(post);
            if (!tonemap)
                return makeError(tonemap.error().code, "tonemapping: " + tonemap.error().message);
            auto added = scene->addFeature(std::move(*tonemap));
            if (!added)
                return makeError(added.error().code, "tonemapping: " + added.error().message);
            hdrTonemap = static_cast<renderer::TonemapFeature *>(*added);
        }
        return {};
    }

    // API-40 : l'effet de bloom, éteint, enregistré à la suite des plugins déjà là ; avec `hdr`, le tonemapping de la création
    // est refait après lui (mêmes réglages), le bloom devant être ajouté à la scène HDR avant.
    core::Result<> addBloom()
    {
        if (!post)
        {
            auto made = renderer::PostContext::create(*context);
            if (!made)
                return makeError(made.error().code, "bloom: " + made.error().message);
            post = std::move(*made);
        }
        auto made = renderer::BloomFeature::create(post);
        if (!made)
            return makeError(made.error().code, "bloom: " + made.error().message);
        // Ce qui dépasse le blanc rayonne (une lueur, un reflet très fort) ; une surface éclairée ordinaire, à peine.
        renderer::BloomSettings &tuned = (*made)->settings();
        tuned.threshold = 1.0f;
        tuned.knee = 0.25f;
        tuned.intensity = 0.12f;
        (*made)->setEnabled(false);
        auto added = scene->addFeature(std::move(*made));
        if (!added)
            return makeError(added.error().code, "bloom: " + added.error().message);
        bloom = static_cast<renderer::BloomFeature *>(*added);
        if (hdrTonemap != nullptr)
        {
            const renderer::TonemapSettings kept = hdrTonemap->settings();
            const bool enabled = hdrTonemap->enabled();
            scene->removeFeature(renderer::TonemapFeature::kName); // hors d'une image : retiré tout de suite
            hdrTonemap = nullptr;
            auto tonemap = renderer::TonemapFeature::create(post);
            if (!tonemap)
                return makeError(tonemap.error().code, "tonemapping: " + tonemap.error().message);
            (*tonemap)->settings() = kept;
            (*tonemap)->setEnabled(enabled);
            auto again = scene->addFeature(std::move(*tonemap));
            if (!again)
                return makeError(again.error().code, "tonemapping: " + again.error().message);
            hdrTonemap = static_cast<renderer::TonemapFeature *>(*again);
        }
        return {};
    }

    // M10 L3 : les réflexions lisent la scène HDR linéaire : enregistrées avant le bloom et le tonemapping, refaits après elles.
    core::Result<renderer::SsrFeature *> addReflections()
    {
        if (ssr != nullptr)
            return ssr;
        if (!post)
        {
            auto made = renderer::PostContext::create(*context);
            if (!made)
                return makeError(made.error().code, "reflections: " + made.error().message);
            post = std::move(*made);
        }
        auto made = renderer::SsrFeature::create(post);
        if (!made)
            return makeError(made.error().code, "reflections: " + made.error().message);
        (*made)->setEnabled(false);
        // Ajoutées d'abord (refusé pendant une image : rien n'est changé), puis le bloom et le tonemapping (un seul des deux
        // tonemappings existe) sont retirés et refaits après elles, mêmes réglages, même état.
        auto added = scene->addFeature(std::move(*made));
        if (!added)
            return makeError(added.error().code, "reflections: " + added.error().message);
        ssr = static_cast<renderer::SsrFeature *>(*added);
        if (auto moved = reappendCameraEffects(); !moved) // REN-20 : les effets de caméra lisent la scène réfléchie
            return std::unexpected(moved.error());
        if (auto moved = reappendBloomAndTonemap(); !moved)
            return std::unexpected(moved.error());
        return ssr;
    }

    // Le bloom et le tonemapping (un seul des deux tonemappings existe) sont retirés et refaits à la fin, mêmes réglages, même état :
    // après un effet de la scène HDR qui vient d'être ajouté (réflexions, effets de caméra). G1304 : les deux nouveaux effets sont
    // créés AVANT de retirer les anciens ; si une création échoue, rien n'a changé (anciens en place, réglages et état gardés).
    core::Result<> reappendBloomAndTonemap()
    {
        renderer::TonemapFeature *const oldTonemap = bloomTonemap != nullptr ? bloomTonemap : hdrTonemap;
        const bool tonemapOfBloom = bloomTonemap != nullptr;
        std::unique_ptr<renderer::BloomFeature> newBloom;
        std::unique_ptr<renderer::TonemapFeature> newTonemap;
        if (bloom != nullptr)
        {
            auto again = renderer::BloomFeature::create(post);
            if (!again)
                return makeError(again.error().code, "bloom: " + again.error().message);
            newBloom = std::move(*again);
            newBloom->settings() = bloom->settings();
            newBloom->setEnabled(bloom->enabled());
        }
        if (oldTonemap != nullptr)
        {
            auto again = renderer::TonemapFeature::create(post);
            if (!again) // le nouveau bloom (pas encore ajouté) est libéré ici : l'ancien reste
                return makeError(again.error().code, "tonemapping: " + again.error().message);
            newTonemap = std::move(*again);
            newTonemap->settings() = oldTonemap->settings();
            newTonemap->setEnabled(oldTonemap->enabled());
        }
        // Hors d'une image (l'appelant vient d'ajouter un plugin, refusé pendant une image) : retraits immédiats, et les noms sont
        // libres pour les ajouts qui suivent.
        if (newBloom)
        {
            scene->removeFeature(renderer::BloomFeature::kName);
            bloom = nullptr;
        }
        if (newTonemap)
        {
            scene->removeFeature(renderer::TonemapFeature::kName);
            bloomTonemap = hdrTonemap = nullptr;
        }
        // Chaque ajout est tenté même si le précédent échoue : un bloom refusé ne fait pas perdre le tonemapping (première erreur
        // rendue).
        core::Result<> result;
        if (newBloom)
        {
            if (auto back = scene->addFeature(std::move(newBloom)); back)
                bloom = static_cast<renderer::BloomFeature *>(*back);
            else
                result = makeError(back.error().code, "bloom: " + back.error().message);
        }
        if (newTonemap)
        {
            if (auto back = scene->addFeature(std::move(newTonemap)); back)
                (tonemapOfBloom ? bloomTonemap : hdrTonemap) = static_cast<renderer::TonemapFeature *>(*back);
            else if (result)
                result = makeError(back.error().code, "tonemapping: " + back.error().message);
        }
        return result;
    }

    // REN-20 : la profondeur de champ puis le flou de mouvement, s'ils existent, retirés et refaits à la fin (mêmes réglages, même
    // état), après des réflexions qui viennent d'être ajoutées ; `blurOnly` : le flou seul, après la profondeur de champ.
    core::Result<> reappendCameraEffects(bool blurOnly = false)
    {
        if (dof != nullptr && !blurOnly)
        {
            // Créée d'abord : si la création échoue, l'ancienne reste en place avec ses réglages.
            auto again = renderer::DepthOfFieldFeature::create(post);
            if (!again)
                return makeError(again.error().code, "depth of field: " + again.error().message);
            (*again)->settings() = dof->settings();
            (*again)->setEnabled(dof->enabled());
            scene->removeFeature(renderer::DepthOfFieldFeature::kName); // hors d'une image : retirée tout de suite
            dof = nullptr;
            auto back = scene->addFeature(std::move(*again));
            if (!back)
                return makeError(back.error().code, "depth of field: " + back.error().message);
            dof = static_cast<renderer::DepthOfFieldFeature *>(*back);
        }
        if (motionBlur != nullptr)
        {
            auto again = renderer::MotionBlurFeature::create(post);
            if (!again)
                return makeError(again.error().code, "motion blur: " + again.error().message);
            (*again)->settings() = motionBlur->settings();
            (*again)->setEnabled(motionBlur->enabled());
            scene->removeFeature(renderer::MotionBlurFeature::kName);
            motionBlur = nullptr;
            auto back = scene->addFeature(std::move(*again));
            if (!back)
                return makeError(back.error().code, "motion blur: " + back.error().message);
            motionBlur = static_cast<renderer::MotionBlurFeature *>(*back);
        }
        return {};
    }

    core::Result<> ensurePost(std::string_view what)
    {
        if (post)
            return {};
        auto made = renderer::PostContext::create(*context);
        if (!made)
            return makeError(made.error().code, std::string(what) + ": " + made.error().message);
        post = std::move(*made);
        return {};
    }

    // REN-20 : profondeur de champ (éteinte), enregistrée après les réflexions, avant le flou, le bloom et le tonemapping.
    core::Result<renderer::DepthOfFieldFeature *> addDepthOfField()
    {
        if (dof != nullptr)
            return dof;
        if (!renderer::DepthOfFieldFeature::supportedBy(device->capabilities()))
            return makeError(ErrorCode::kUnsupported, "depth of field: the device has fewer than two color attachments");
        if (auto made = ensurePost("depth of field"); !made)
            return std::unexpected(made.error());
        auto made = renderer::DepthOfFieldFeature::create(post);
        if (!made)
            return makeError(made.error().code, "depth of field: " + made.error().message);
        (*made)->setEnabled(false);
        auto added = scene->addFeature(std::move(*made));
        if (!added)
            return makeError(added.error().code, "depth of field: " + added.error().message);
        dof = static_cast<renderer::DepthOfFieldFeature *>(*added);
        scene->setDepthAsTextureEnabled(true); // la profondeur de la scène est lue
        if (auto moved = reappendCameraEffects(true); !moved)
            return std::unexpected(moved.error());
        if (auto moved = reappendBloomAndTonemap(); !moved)
            return std::unexpected(moved.error());
        return dof;
    }

    // REN-20 : flou de mouvement (éteint), enregistré après la profondeur de champ, avant le bloom et le tonemapping.
    core::Result<renderer::MotionBlurFeature *> addMotionBlur()
    {
        if (motionBlur != nullptr)
            return motionBlur;
        if (auto made = ensurePost("motion blur"); !made)
            return std::unexpected(made.error());
        auto made = renderer::MotionBlurFeature::create(post);
        if (!made)
            return makeError(made.error().code, "motion blur: " + made.error().message);
        (*made)->setEnabled(false);
        auto added = scene->addFeature(std::move(*made));
        if (!added)
            return makeError(added.error().code, "motion blur: " + added.error().message);
        motionBlur = static_cast<renderer::MotionBlurFeature *>(*added);
        scene->setDepthAsTextureEnabled(true);
        if (auto moved = reappendBloomAndTonemap(); !moved)
            return std::unexpected(moved.error());
        return motionBlur;
    }

    // REN-20 : mode de mise à l'échelle (créé la première fois) puis échelle de rendu.
    core::Result<> applyUpscaler(Upscaler wanted, float scale)
    {
        if (wanted == Upscaler::kFsr1 && !fsr1Made)
        {
            if (auto made = renderer::enableFsr1(*scene, *context); !made)
                return makeError(made.error().code, "FSR1 upscaling: " + made.error().message);
            fsr1Made = true;
        }
        else if (wanted == Upscaler::kTaau && !taauMade)
        {
            if (auto made = renderer::enableTaau(*scene, *context); !made)
                return makeError(made.error().code, "TAAU upscaling: " + made.error().message);
            taauMade = true;
        }
        const char *name = wanted == Upscaler::kFsr1   ? renderer::Fsr1UpscaleMode::kName
                           : wanted == Upscaler::kTaau ? renderer::TaauUpscaleMode::kName
                                                       : "bilinear-blit";
        if (!scene->setActiveUpscaleMode(name))
            return makeError(ErrorCode::kUnsupported, std::string("upscaling: the renderer refused the mode ") + name);
        upscaler = wanted;
        renderScale = scale;
        if (!dynamic || !dynamic->enabled())
            scene->setRenderScale(scale); // < 1 : mise à l'échelle active ; 1 : copie 1:1 (le TAAU tourne quand même)
        return {};
    }

    // REN-20 : options --dof, --motion-blur, --dynamic-resolution, --upscale et --render-scale, à la création. Un refus (mode non
    // pris en charge) est un avertissement : l'application tourne sans.
    void applyCommandLineEffects()
    {
        const ApplicationSettings &cfg = settings;
        if (cfg.depthOfField)
        {
            if (auto added = addDepthOfField(); added)
            {
                (*added)->settings() = *cfg.depthOfField;
                (*added)->setEnabled(true);
            }
            else
                LOG_WARNING("--dof: ", added.error().message, " (no depth of field)");
        }
        if (cfg.motionBlur)
        {
            if (auto added = addMotionBlur(); added)
            {
                (*added)->settings().shutter = *cfg.motionBlur;
                (*added)->setEnabled(true);
            }
            else
                LOG_WARNING("--motion-blur: ", added.error().message, " (no motion blur)");
        }
        if (cfg.upscaler || cfg.renderScale)
        {
            if (auto applied = applyUpscaler(cfg.upscaler.value_or(Upscaler::kBilinear), cfg.renderScale.value_or(1.0f)); !applied)
                LOG_WARNING("--upscale: ", applied.error().message);
        }
        if (cfg.dynamicResolution)
        {
            renderer::DynamicResolutionSettings tuned;
            tuned.targetFrameTimeMs = *cfg.dynamicResolution;
            if (auto applied = applyDynamicResolution(tuned); !applied)
                LOG_WARNING("--dynamic-resolution: ", applied.error().message);
        }
    }

    // REN-20 : résolution dynamique allumée (créée la première fois, avec ses minuteries GPU si le périphérique en a) ou éteinte.
    core::Result<> applyDynamicResolution(const std::optional<renderer::DynamicResolutionSettings> &wanted)
    {
        if (!wanted)
        {
            if (dynamic && dynamic->enabled())
            {
                dynamic->setEnabled(false);
                restoreScale = true;
            }
            return {};
        }
        if (!dynamic)
        {
            auto made = renderer::DynamicResolution::create(*wanted);
            if (!made)
                return makeError(made.error().code, "dynamic resolution: " + made.error().message);
            dynamic.emplace(std::move(*made));
            if (auto timer = dynamic->attachGpuTimer(*device); !timer)
            {
                if (timer.error().code != ErrorCode::kUnsupported)
                {
                    dynamic.reset();
                    return makeError(timer.error().code, "dynamic resolution: " + timer.error().message);
                }
                LOG_WARNING("dynamic resolution: the device has no timestamp queries; the frame time is measured on the CPU");
            }
        }
        else if (auto set = dynamic->setSettings(*wanted); !set)
            return makeError(set.error().code, "dynamic resolution: " + set.error().message);
        dynamic->setEnabled(true);
        restoreScale = false;
        return {};
    }

    // M10 L7 : fin de la cuisson : lecture du GPU, fichier écrit (dossiers créés).
    core::Result<> finishBake()
    {
        auto data = bake->finish();
        bake.reset();
        if (!data)
        {
            lightmapJob.reset();
            return makeError(data.error().code, "bakeLighting: " + data.error().message);
        }
        if (auto lit = bakeLightmapsInto(*data); !lit) // M10 L7c-7 : les lightmaps préparées au début, dans le même fichier
            return lit;
        return writeBaked(*data);
    }

    // M10 L7c-7 : lightmaps chargées (`loadBakedLighting`) : plugin ajouté s'il manque, puis lues si la scène est la leur. Une
    // lumière Baked n'est éteinte en temps réel que si ses données sont lues (grille, ou lightmaps qui correspondent) : un fichier
    // de lightmaps seules qui ne correspond pas laisse les lumières telles quelles.
    core::Result<> applyLightmaps(const renderer::LightmapData &data)
    {
        if (lightmaps == nullptr)
        {
            auto feature = renderer::LightmapFeature::create(*context);
            if (!feature)
                return std::unexpected(feature.error());
            auto added = scene->addFeature(std::move(*feature));
            if (!added)
                return std::unexpected(added.error());
            lightmaps = static_cast<renderer::LightmapFeature *>(*added);
            system->setLightmaps(lightmaps);
        }
        const std::vector<bool> bare = followersWithoutLightmap();
        auto applied =
            detail::applySceneLightmaps(*lightmaps, &system->lights(), data, *system, resources, lightmapGeometries, *scene, shadows);
        if (!applied)
            return std::unexpected(applied.error());
        adoptLightmapPrograms(bare);
        if (*applied)
            LOG_INFO("Lightmaps loaded: ", data.objects.size(), " object(s), ", data.pageCount, " page(s) of ", data.pageSize, " texels");
        return {};
    }

    // M10 L7c-7 : lightmaps préparées par `bakeLighting` (s'il y en a), cuites (CPU, ou GPU : M10 bis L14) et ajoutées à `data`.
    core::Result<> bakeLightmapsInto(renderer::BakedLighting &data)
    {
        if (!lightmapJob)
            return {};
        auto baked = detail::runLightmapBake(*lightmapJob, context.get());
        lightmapJob.reset();
        if (!baked)
            return makeError(baked.error().code, "bakeLighting: " + baked.error().message);
        data.lightmaps = std::move(*baked);
        return {};
    }

    // Fichier écrit (dossiers créés), durée journalisée et annoncée à `orosmo bake`.
    core::Result<> writeBaked(const renderer::BakedLighting &data)
    {
        std::error_code ec;
        if (bakeFile.has_parent_path())
            std::filesystem::create_directories(bakeFile.parent_path(), ec);
        if (auto saved = renderer::saveBakedLighting(bakeFile, data); !saved)
            return makeError(saved.error().code, "bakeLighting: " + saved.error().message);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - bakeStarted).count();
        LOG_INFO("Baked lighting written to ", bakeFile.string(), " (", bakeFrames, " frames, ", static_cast<long long>(ms), " ms)");
        // M10 L7b : `orosmo bake` (ORS_PROGRESS=1) lit le fichier écrit sur la sortie standard ; une ligne par fichier.
        if (const char *progress = std::getenv("ORS_PROGRESS"); progress != nullptr && std::string_view(progress) == "1")
        {
            std::error_code absoluteError;
            const std::filesystem::path shown = std::filesystem::absolute(bakeFile, absoluteError);
            std::cout << "@@ors baked " << static_cast<long long>(ms) << ' ' << (absoluteError ? bakeFile : shown).string() << std::endl;
        }
        return {};
    }

    // M10 L7d : pose la lumière du chemin à la keyframe `k` ; la cuisson commence `kKeyframeSettleFrames` images plus tard (la
    // lumière déplacée est envoyée, ses ombres refaites).
    static constexpr std::uint32_t kKeyframeSettleFrames = 2;
    void placeKeyframe(std::uint32_t k)
    {
        const BakedLightPath &path = *bakePath;
        const double t = static_cast<double>(k) / static_cast<double>(path.keyframes - 1);
        (void)simulation->world().setPositionNow(path.light, path.positionAt(t));
        bakeKeyframe = k;
        bakeSettle = kKeyframeSettleFrames;
        bakeFile = renderer::bakedKeyframePath(bakeBase, k);
    }

    // M10 L7d : une image du keyframed bake sans cuisson en cours : attente, puis cuisson de la keyframe posée.
    core::Result<> stepKeyframes()
    {
        if (bakeSettle > 0)
        {
            --bakeSettle;
            return {};
        }
        auto started = renderer::GiBake::begin(*gi, system->lights(), bakePathSettings);
        if (!started)
            return makeError(started.error().code,
                             "bakeLighting: keyframe " + std::to_string(bakeKeyframe) + ": " + started.error().message);
        bake.emplace(std::move(*started));
        bakeStarted = std::chrono::steady_clock::now();
        bakeFrames = 0;
        return {};
    }

    // M10 L7d : keyframes chargées : blend de t renvoyé au plugin quand t a changé.
    void applyBlend()
    {
        if (!blendDirty || keyframes.empty() || gi == nullptr || bake)
            return;
        blendDirty = false;
        const renderer::KeyframeBlend k = renderer::keyframeBlend(blendT, static_cast<std::uint32_t>(keyframes.size()));
        core::Result<> r = renderer::blendBakedLighting(keyframes[k.first], keyframes[k.second], k.weight, blended);
        if (r)
            r = renderer::updateBakedLighting(*gi, keyframeProbes, blended);
        if (!r)
        {
            LOG_WARNING("baked lighting keyframes: ", r.error().message, " (the blend stops)");
            keyframes.clear();
            keyframeProbes.clear();
        }
    }

    // M10 L6 : l'éclairage global est enregistré après les ombres (ses captures lisent l'atlas de l'image) et avant les réflexions
    // écran (qui lisent ses sondes de reflet) : si elles existent déjà, elles sont refaites après lui, mêmes réglages, même état.
    core::Result<renderer::GiFeature *> addGlobalIllumination(const renderer::GiSettings &settings)
    {
        if (gi != nullptr)
        {
            if (auto r = gi->setSettings(settings); !r)
                return std::unexpected(r.error());
            giDynamic = settings.dynamicUpdates;
            return gi;
        }
        giDynamic = settings.dynamicUpdates;
        auto made = renderer::GiFeature::create(*context, settings);
        if (!made)
            return makeError(made.error().code, "global illumination: " + made.error().message);
        auto added = scene->addFeature(std::move(*made));
        if (!added)
            return makeError(added.error().code, "global illumination: " + added.error().message);
        gi = static_cast<renderer::GiFeature *>(*added);
        if (ssr != nullptr)
        {
            const renderer::SsrSettings kept = ssr->settings();
            const bool enabled = ssr->enabled();
            scene->removeFeature(renderer::SsrFeature::kName); // hors d'une image : retiré tout de suite
            ssr = nullptr;
            auto again = addReflections();
            if (!again)
                return std::unexpected(again.error());
            (*again)->settings() = kept;
            (*again)->setEnabled(enabled);
        }
        return gi;
    }

    // G1295 : avant `beginFrame`, les programmes imposés des maillages suivis sont ceux des définitions courantes de la scène
    // (variantes réceptrices gardées par le plugin des ombres : seule une combinaison nouvelle compile). Rien tant que la révision
    // des définitions ne change pas.
    core::Result<> syncFollowers()
    {
        if (shadows == nullptr || followers.empty())
            return {};
        // Maillages retirés des ressources : oubliés à chaque appel, même sans nouvelle révision (revue de la PR #170 : sinon leurs
        // entrées s'accumulaient entre deux changements de définitions, et chaque inscription les parcourait).
        std::erase_if(followers, [this](const Follower &f) { return resources.meshes.get(f.mesh) == nullptr; });
        const std::uint64_t revision = scene->revision();
        if (followers.empty() || revision == followedRevision)
            return {};
        // Une variante qui ne compile pas est signalée une fois (l'image échoue) puis n'est plus retentée tant que la révision ne
        // change pas : sans cela chaque image recompilerait et échouerait de nouveau (revue de la PR #170). Les maillages gardent
        // alors leurs programmes, et un dessin qui ne trouve pas ses liaisons est refusé par le RHI (G1296), sans plantage.
        followedRevision = revision;
        auto plain = shadows->receiverProgramWith(scene->shaderDefines());
        auto instanced = plain ? shadows->receiverProgramWith(scene->shaderDefines(), true) : plain;
        if (!plain || !instanced)
            return makeError((!plain ? plain : instanced).error().code,
                             "scene defines changed: shadow receiver variant: " + (!plain ? plain : instanced).error().message);
        std::shared_ptr<renderer::ShaderProgram> lit;
        if (const std::vector<renderer::Define> lightmapDefines = scene->lightmapShaderDefines(); !lightmapDefines.empty())
        {
            auto made = shadows->receiverProgramWith(lightmapDefines);
            if (!made)
                return makeError(made.error().code, "scene defines changed: shadow receiver lightmap variant: " + made.error().message);
            lit = *made;
        }
        // Un programme est à nous seulement s'il est celui que l'application a posé ou adopté (même objet) ; sinon, quelqu'un d'autre
        // l'a choisi, même s'il est la variante des définitions courantes (le cache du plugin des ombres rend le même objet pour les
        // mêmes définitions : un programme posé à la main ne doit pas être adopté pour autant, revue de la PR #170).
        const auto follow = [](const std::shared_ptr<renderer::ShaderProgram> &current, std::weak_ptr<renderer::ShaderProgram> &mine,
                               const std::shared_ptr<renderer::ShaderProgram> &wanted, auto &&set)
        {
            if (current == nullptr || current != mine.lock())
                return;
            set(wanted);
            mine = wanted;
        };
        for (Follower &f : followers)
        {
            renderer::Mesh &mesh = *resources.meshes.get(f.mesh);
            follow(mesh.program(), f.program, *plain, [&mesh](const auto &p) { mesh.setProgram(p); });
            follow(mesh.instancedProgram(), f.instanced, *instanced, [&mesh](const auto &p) { mesh.setInstancedProgram(p); });
            // Sans définitions de lightmap (lightmaps éteintes, ou plugin sans données) : la variante suivie est gardée telle quelle,
            // elle n'est pas lue tant qu'aucun dessin n'est « avec lightmap » ; rallumées, elle passe aux nouvelles définitions
            // (revue de la PR #170 : l'effacer ici perdait le suivi, et le maillage restait sans sa lightmap après `setEnabled(true)`).
            if (lit != nullptr)
                follow(mesh.lightmapProgram(), f.lightmap, lit, [&mesh](const auto &p) { mesh.setLightmapProgram(p); });
        }
        return {};
    }

    // G1295 : maillages suivis sans variante avec lightmap, relevés juste avant `applySceneLightmaps` (qui n'en pose qu'à ceux-là).
    std::vector<bool> followersWithoutLightmap() const
    {
        std::vector<bool> bare(followers.size(), false);
        for (std::size_t i = 0; i < followers.size(); ++i)
            if (const renderer::Mesh *mesh = resources.meshes.get(followers[i].mesh); mesh != nullptr)
                bare[i] = mesh->lightmapProgram() == nullptr;
        return bare;
    }

    // G1295 : les variantes avec lightmap qu'`applySceneLightmaps` vient de poser sur des maillages suivis (`bare` : ceux qui n'en
    // avaient pas juste avant) leur appartiennent désormais (elles suivront les définitions de la scène comme les autres). Seul ce
    // chemin adopte un programme : une variante posée à la main avant n'est pas prise (revue de la PR #170).
    void adoptLightmapPrograms(const std::vector<bool> &bare)
    {
        const std::vector<renderer::Define> lightmapDefines = scene->lightmapShaderDefines();
        if (shadows == nullptr || followers.empty() || lightmapDefines.empty())
            return;
        auto lit = shadows->receiverProgramWith(lightmapDefines); // celle qu'`applySceneLightmaps` vient de poser (gardée par le plugin)
        if (!lit)
            return;
        for (std::size_t i = 0; i < followers.size() && i < bare.size(); ++i)
            if (const renderer::Mesh *mesh = resources.meshes.get(followers[i].mesh);
                bare[i] && mesh != nullptr && mesh->lightmapProgram() == *lit)
                followers[i].lightmap = *lit;
    }

    // API-40 : avant `beginFrame` de la scène, le bloom de cette image (format de la scène compris, pris par ce `beginFrame`).
    core::Result<> syncBloom()
    {
        const bool wanted = bloomMode == BloomMode::kOn || (bloomMode == BloomMode::kAuto && system && system->stats().glowing > 0);
        if (wanted == bloomOn)
            return {};
        if (wanted && bloom == nullptr)
        {
            if (auto added = addBloom(); !added)
                return added;
            if (!settings.hdr)
            {
                auto tonemap = renderer::TonemapFeature::create(post);
                if (!tonemap)
                    return makeError(tonemap.error().code, "bloom: " + tonemap.error().message);
                renderer::TonemapSettings &plain = (*tonemap)->settings();
                plain.tonemapper = renderer::Tonemapper::kClamp; // les couleurs de la scène RGBA8, bornées de même
                plain.encodeSrgb = false;
                plain.exposureEv = 0.0f;
                plain.useAutoExposure = false;
                (*tonemap)->setEnabled(false);
                auto added = scene->addFeature(std::move(*tonemap));
                if (!added)
                    return makeError(added.error().code, "bloom: " + added.error().message);
                bloomTonemap = static_cast<renderer::TonemapFeature *>(*added);
            }
        }
        if (bloom == nullptr)
            return {};
        bloom->setEnabled(wanted);
        if (bloomTonemap != nullptr)
            bloomTonemap->setEnabled(wanted);
        if (!settings.hdr)
            if (auto format = scene->setSceneColorFormat(wanted ? rhi::Format::kRGBA16Float : rhi::Format::kRGBA8Unorm); !format)
                return makeError(format.error().code, "bloom: " + format.error().message);
        bloomOn = wanted;
        return {};
    }

    core::Result<> createUi()
    {
        if (!settings.ui)
            return {};
        text = std::make_unique<ui::TextRenderer>();
        const fs::path fontPath = resourceDirectory / settings.font;
        if (!text->init(static_cast<unsigned>(settings.width), static_cast<unsigned>(settings.height)) ||
            !text->loadFont(fontPath.string(), "default", settings.fontSize))
            return makeError(ErrorCode::kNotFound, "UI font cannot be loaded: " + fontPath.string());
        text->setActiveFont("default");
        font = std::make_unique<ui::TextRendererFont>(*text, static_cast<float>(settings.fontSize));
        ui = std::make_unique<ui::Ui>(*font);
        if (!settings.theme.empty())
        {
            const fs::path themePath = resourceDirectory / settings.theme;
            if (auto theme = ui->themes().load(themePath); !theme)
                return makeError(theme.error().code, "UI theme " + themePath.string() + ": " + theme.error().message);
        }
        return {};
    }

    core::Result<> startGame()
    {
        if (!settings.game || !settings.game->start)
            return {};
        const GameTargets targets{.world = &simulation->world(), .simulation = simulation.get(), .actions = ui ? &ui->actions() : nullptr};
        auto started = settings.game->start(targets);
        if (!started)
        {
            if (settings.game->required)
                return makeError(started.error().code, "game logic: " + started.error().message);
            LOG_WARNING("Game logic not started: ", started.error().describe());
            return {};
        }
        game.emplace(std::move(*started));
        return {};
    }

    core::Result<> capture()
    {
        std::error_code ec;
        fs::create_directories(settings.captureDirectory, ec);
        if (ec || !fs::is_directory(settings.captureDirectory))
            return makeError(ErrorCode::kIo,
                             "capture: cannot create " + settings.captureDirectory.string() + (ec ? ": " + ec.message() : std::string()));
        const fs::path scenePath = settings.captureDirectory / "scene.png";
        const fs::path uiPath = settings.captureDirectory / "ui.png";
        if (auto saved = scene->saveColorPng(scenePath); !saved)
            return makeError(saved.error().code, "capture " + scenePath.string() + ": " + saved.error().message);
        if (auto saved = renderer::savePng(*device, composed.color(0), uiPath); !saved)
            return makeError(saved.error().code, "capture " + uiPath.string() + ": " + saved.error().message);
        return {};
    }

    // Cible de l'image : `composed` à la même taille ; à une nouvelle taille, `resized`, publiée par `publishComposed` après une
    // image réussie : si elle échoue, `readOutput` lit encore la dernière image composée, à la taille de `outputSize`.
    core::Result<renderer::RenderTarget *> ensureComposed(rhi::Extent2D size)
    {
        if (composed.valid() && composed.width() == size.width && composed.height() == size.height)
            return &composed;
        if (!resized.valid())
        {
            auto target = renderer::RenderTarget::create(*device, {.size = size, .depth = false, .debugName = "app.composed"});
            if (!target)
                return std::unexpected(target.error());
            resized = std::move(*target);
        }
        else if (auto r = resized.resize(size.width, size.height); !r)
            return std::unexpected(r.error());
        return &resized;
    }

    void publishComposed(const renderer::RenderTarget *target)
    {
        if (target != &resized) // nul compris
            return;
        composed = std::move(resized);
        resized.reset();
    }
};

Application::Application(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}
Application::~Application() = default;

core::Result<std::unique_ptr<Application>> Application::create(ApplicationSettings settings)
{
    if (settings.width <= 0 || settings.height <= 0)
        return makeError(ErrorCode::kInvalidArgument, "Application: width and height must be positive");
    auto impl = std::make_unique<Impl>();
    impl->settings = std::move(settings);
    ApplicationSettings &s = impl->settings;
    impl->gamepadNavigation = s.gamepadNavigation;
    impl->resourceDirectory = s.resourceDirectory.empty() ? defaultResourceDirectory() : s.resourceDirectory;

    // M10 bis L15 : chemin du rapport vérifié avant toute image ; le rapport veut les temps GPU des passes, sauf refus explicite
    // (`perfGpuTimings` faux : temps CPU seuls, comme `--gpu-timings off` de la démo ; revue de la PR #153).
    if (!s.perfReport.empty())
    {
        if (auto checked = renderer::checkPerfReportPath(s.perfReport); !checked)
            return std::unexpected(checked.error());
        if (s.perfGpuTimings)
            s.gpuTimings = true;
    }

    if (auto graphics = impl->createGraphics(); !graphics)
        return std::unexpected(graphics.error());
    if (!s.perfReport.empty()) // après le périphérique : ses compteurs de commandes partent d'ici
        impl->perf = std::make_unique<renderer::PerfRecorder>(s.perfWarmupFrames, impl->device.get());

    // M10 L9 : temps GPU de chaque passe du graphe (`RenderGraph/<passe>` du Profiler).
    if (s.gpuTimings)
    {
        // Le fournisseur du Profiler est unique : une autre application qui l'a déjà installé le garde (le remplacer laisserait
        // ses passes sans encodeur lié, donc sans mesure). Celle-ci n'a alors pas de minuteries GPU (`gpuTimingsActive` faux).
        if (!impl->device->capabilities().timestampQueries)
            LOG_WARNING("gpuTimings: the device has no timestamp queries; the passes are timed on the CPU");
        else if (core::Profiler::GetGpuTimerFactory() != nullptr)
            LOG_WARNING("gpuTimings: another GPU timer provider is already installed in the Profiler (another application); "
                        "this application's passes get no GPU timers");
        else
        {
            impl->gpuTimers = std::make_unique<renderer::ProfilerGpuTimerFactory>(*impl->device);
            core::Profiler::SetGpuTimerFactory(impl->gpuTimers.get());
        }
    }

    impl->simulation = std::make_unique<sim::Simulation>(s.simulation);
    auto system = SceneRenderSystem::create(*impl->context, impl->simulation->world(), impl->resources, impl->shadows);
    if (!system)
        return makeError(system.error().code, "scene render system: " + system.error().message);
    impl->system = std::move(*system);
    impl->scene->setLights(&impl->system->lights());
    if (impl->shadows != nullptr)
        impl->shadows->setLights(&impl->system->lights());
    impl->system->lights().setRealtimeShadows(impl->scene->drawsRealtimeShadows()); // G1400 : puis relu à chaque image

    impl->camera.setPosition({0.0f, 2.0f, 5.0f});
    impl->camera.lookAt({0.0f, 0.0f, 0.0f});
    impl->camera.setFovDegrees(60.0f);
    impl->camera.setNearPlane(0.1f);
    impl->camera.setFarPlane(1000.0f);

    if (auto created = impl->createUi(); !created)
        return std::unexpected(created.error());
    std::unique_ptr<Application> application(new Application(std::move(impl)));
    Impl &made = *application->impl_;
    if (auto modules = application->startProjectModules(); !modules) // M11 : avant le jeu, qui peut employer leurs composants
        return std::unexpected(modules.error());
    if (auto started = made.startGame(); !started)
        return std::unexpected(started.error());

    if (made.ui)
    {
        ViewHostSettings views = s.views;
        views.game = made.game ? &*made.game : nullptr;
        made.views = std::make_unique<ViewHost>(*made.ui, std::move(views));
    }

    made.applyCommandLineEffects(); // REN-20 : avant le jeu et ses premiers maillages (le flou et le TAAU écrivent le mouvement)
    made.timer.emplace(s.clock != nullptr ? *s.clock : made.steadyClock, s.maxFrameDelta);
    return application;
}

core::Result<> Application::startProjectModules()
{
    const auto manual = [&](std::string_view name)
    { return std::ranges::find(impl_->settings.manualModules, name) != impl_->settings.manualModules.end(); };
    for (const ModuleEntry &entry : projectModules())
    {
        if (manual(entry.name))
            continue;
        const char *missing = nullptr;
        for (const char *dependency : entry.dependencies)
        {
            if (manual(dependency))
                return makeError(ErrorCode::kInvalidArgument, std::string("module ") + entry.name + " depends on " + dependency +
                                                                  ", which the program starts itself: name it in manualModules too");
            if (!moduleStarted(dependency))
                missing = dependency;
        }
        if (missing != nullptr)
        {
            LOG_WARNING("Module ", entry.name, " not started: it depends on ", missing, ", which is not started");
            continue;
        }
        auto started = startModule(entry.name);
        if (!started && started.error().code == ErrorCode::kUnsupported)
            LOG_WARNING(started.error().message, " (left out)");
        else if (!started)
            return started;
    }
    return {};
}

core::Result<> Application::startModule(std::string_view name)
{
    const auto modules = projectModules();
    const auto entry = std::ranges::find(modules, name, [](const ModuleEntry &e) { return std::string_view(e.name); });
    const std::string label = "module " + std::string(name);
    if (entry == modules.end())
        return makeError(ErrorCode::kNotFound, label + ": not in this program (see `orosmo addon list`)");
    if (moduleStarted(name))
        return makeError(ErrorCode::kAlreadyExists, label + ": already started");
    for (const char *dependency : entry->dependencies)
        if (!moduleStarted(dependency))
            return makeError(ErrorCode::kInvalidArgument, label + ": " + dependency + ", which it depends on, is not started");
    auto context = std::make_unique<ModuleContext>(*this, std::string(name), impl_->resourceDirectory / "addons" / name);
    if (auto registered = entry->registerModule(*context); !registered)
        return makeError(registered.error().code, label + ": " + registered.error().message);
    impl_->modules.push_back(std::move(context));
    LOG_INFO("Module started: ", name);
    return {};
}

bool Application::moduleStarted(std::string_view name) const noexcept
{
    return std::ranges::any_of(impl_->modules, [&](const auto &module) { return module->name() == name; });
}

std::span<const std::unique_ptr<ModuleContext>> Application::modules() const noexcept { return impl_->modules; }

core::Result<renderer::RenderFeature *> Application::addSceneFeature(std::unique_ptr<renderer::RenderFeature> feature)
{
    Impl &s = *impl_;
    if (feature == nullptr)
        return makeError(ErrorCode::kInvalidArgument, "addSceneFeature: no feature");
    if (s.bloom != nullptr || s.bloomTonemap != nullptr || s.hdrTonemap != nullptr)
    {
        if (auto made = s.ensurePost("addSceneFeature"); !made)
            return std::unexpected(made.error());
    }
    const std::string name = feature->name();
    auto added = s.scene->addFeature(std::move(feature));
    if (!added)
        return added;
    if (auto moved = s.reappendBloomAndTonemap(); !moved)
    {
        s.scene->removeFeature(name); // une erreur rendue ne laisse pas l'effet en place
        return std::unexpected(moved.error());
    }
    return added;
}

int Application::main(int argc, char **argv, ApplicationSettings settings, const SetupCallback &setup)
{
    const std::string program = argc > 0 && argv[0] != nullptr ? fs::path(argv[0]).filename().string() : std::string("app");
    auto parsed = parseArguments(settings, argc, argv);
    if (!parsed)
    {
        std::cerr << parsed.error().message << '\n' << usage(program);
        return EXIT_FAILURE;
    }
    if (!*parsed)
    {
        std::cout << usage(program);
        return EXIT_SUCCESS;
    }
    core::setWorkingDirectoryToExecutable();
    if (settings.logFile.empty())
        SET_LOG_FILE_DEFAULT;
    else
        SET_LOG_FILE(settings.logFile.string());

    int code = EXIT_FAILURE;
    {
        auto app = create(std::move(settings));
        if (!app)
        {
            LOG_ERROR(1, app.error().message);
            std::cerr << app.error().message << '\n';
        }
        else if (auto ready = setup ? setup(**app) : core::Result<>(); !ready)
        {
            LOG_ERROR(1, "setup: ", ready.error().message);
            std::cerr << "setup: " << ready.error().message << '\n';
        }
        else
        {
            code = (*app)->run() ? EXIT_SUCCESS : EXIT_FAILURE;
        }
    }
    platform::Window::terminate();
    FLUSH_LOG_TO_FILE;
    return code;
}

bool Application::run()
{
    bool ok = true;
    while (!impl_->quit)
    {
        auto continued = frame();
        if (!continued)
        {
            LOG_ERROR(1, "Frame failed: ", continued.error().message);
            std::cerr << "Frame failed: " << continued.error().message << '\n';
            ok = false;
            break;
        }
        if (!*continued)
            break;
    }
    if (const auto callback = impl_->onExit)
        (*callback)(*this);
    for (std::size_t i = impl_->modules.size(); i-- > 0;)
        if (const auto callback = impl_->modules[i]->onExit_)
            (*callback)(*this);
    // M10 bis L15 : boucle arrêtée sans passer par la limite d'images (fenêtre fermée) : rapport des images mesurées. Arrêtée
    // sur une erreur : mesure interrompue, pas de rapport (comme la démo ; revue de la PR #153).
    if (impl_->perf && impl_->perfPending && !ok)
    {
        LOG_WARNING("Performance report not written: the loop stopped on an error after ", impl_->perf->frames(), " frames");
        impl_->perfPending = false;
    }
    if (impl_->perf && impl_->perfPending)
    {
        if (auto written = writePerfReport(); !written)
        {
            LOG_ERROR(1, written.error().message);
            std::cerr << written.error().message << '\n';
            ok = false;
        }
    }
    impl_->device->waitIdle();
    // Boucle arrêtée (fenêtre fermée) avant l'image de la capture demandée : échec, comme une limite d'images trop basse.
    if (ok && impl_->captureOk && !impl_->settings.captureDirectory.empty() && !impl_->captureAttempted)
    {
        const std::string message = "capture not written: the loop stopped after " + std::to_string(impl_->frame) +
                                    " frames, before captureFrames (" + std::to_string(impl_->settings.captureFrames) + ")";
        LOG_ERROR(1, message);
        std::cerr << message << '\n';
        impl_->captureOk = false;
    }
    // M10 L7 : boucle arrêtée pendant une cuisson demandée par --bake-lighting : fichier non écrit, échec.
    if (ok && impl_->bakeOk && impl_->settings.bakeLighting && (impl_->bake || impl_->bakePath || !impl_->bakeAttempted))
    {
        const std::string message = "--bake-lighting: the loop stopped before the baked lighting was written";
        LOG_ERROR(1, message);
        std::cerr << message << '\n';
        impl_->bakeOk = false;
    }
    impl_->bake.reset();
    impl_->bakePath.reset();
    return ok && impl_->captureOk && impl_->bakeOk;
}

core::Result<bool> Application::frame()
{
    Impl &s = *impl_;
    const ApplicationSettings &cfg = s.settings;
    const bool capturing = !cfg.captureDirectory.empty();
    const bool fixedSize = cfg.headless || capturing;
    const bool fixed = fixedSize && cfg.clock == nullptr; // une horloge fournie (test) donne le delta, même sans fenêtre
    if (s.window)
    {
        if (s.window->shouldClose() || !s.window->newFrame())
        {
            // Fermée, ou inutilisable (A75.16). M10 bis L15 : une boucle du programme (sans `run`) s'arrête ici : rapport écrit
            // (revue de la PR #153).
            if (s.perf && s.perfPending)
            {
                if (auto written = writePerfReport(); !written)
                    return std::unexpected(written.error());
            }
            return false;
        }
    }
    // M10 bis L15 : durée de l'image et part bloquée (début d'image du périphérique, présentation), seulement pour --perf-report.
    const auto perfStart = std::chrono::steady_clock::now();
    std::chrono::steady_clock::duration perfWait{0};

    if (s.window)
        s.gamepads.poll();
    if (s.onFrameStart)
    {
        FrameTime start;
        start.fixedStep = s.simulation->stepSeconds();
        start.frame = s.frame;
        start.simulationStep = s.simulation->stepIndex();
        (*std::shared_ptr(s.onFrameStart))(*this, start);
    }

    // 1. Temps : delta réel borné, ou un pas fixe (sans fenêtre, capture : même image à chaque exécution).
    core::Nanoseconds delta = s.timer->tick();
    if (fixed)
        delta = s.simulation->settings().step; // le pas courant (`setStep`)
    FrameTime time;
    time.dt = std::chrono::duration<double>(delta).count();
    time.fixedStep = s.simulation->stepSeconds();
    time.frame = s.frame;

    // 2. Jeu et simulation.
    if (s.game)
        s.game->update(time.dt);
    if (!s.paused)
        time.steps = s.simulation->advance(delta);
    time.alpha = s.simulation->alpha();
    time.simulationStep = s.simulation->stepIndex();

    // 3. Logique de l'application.
    for (const auto &module : s.modules) // une image entière laissée à `oro::Game`, qui les prend au début de la suivante
        if (!module->gameParts_.empty() && !module->gameSeen_ && module->unseenFrames_ < 2)
            if (++module->unseenFrames_ == 2)
                LOG_WARNING("Module ", module->name(), ": its monitors need the simple API (oro::Game), which this program does not use");
    for (std::size_t i = 0; i < s.modules.size(); ++i) // par indice : un rappel peut démarrer un module
        if (const auto callback = s.modules[i]->onUpdate_)
            (*callback)(*this, time);
    if (s.onUpdate)
        (*std::shared_ptr(s.onUpdate))(*this, time);

    // Taille de l'image : fenêtre (tampon d'image), ou fixe.
    int viewW = cfg.width;
    int viewH = cfg.height;
    int pixelW = cfg.width;
    int pixelH = cfg.height;
    if (s.window && !fixedSize)
    {
        viewW = s.window->getWidth();
        viewH = s.window->getHeight();
        s.window->getFramebufferSize(pixelW, pixelH);
    }

    // 4. Interface.
    const float dt = static_cast<float>(time.dt);
    if (s.views)
        s.views->update(); // développement : vue reconstruite après un .cui enregistré (hors de Ui::update)
    for (const auto &overlay : s.overlays)
        overlay->host->update(); // API-29 : vue d'une couche construite par la bibliothèque de jeu, reconstruite de même
    if (s.ui)
    {
        ui::InputFrame input = s.window ? ui::readWindowInput(*s.window, dt) : ui::InputFrame{};
        if (s.window && fixedSize && s.window->getWidth() > 0 && s.window->getHeight() > 0)
        {
            // Capture avec fenêtre : l'interface est mise en page à width × height puis étirée sur la fenêtre.
            input.mouse *= glm::vec2(static_cast<float>(viewW) / static_cast<float>(s.window->getWidth()),
                                     static_cast<float>(viewH) / static_cast<float>(s.window->getHeight()));
        }
        input.deltaTime = dt;
        if (s.debugTools && s.debugTools->isOpen())
        {
            // API-25 : les outils de debug d'abord (dessinés au-dessus) ; l'interface ne reçoit pas ce qu'ils prennent.
            s.debugTools->inspect(s.ui.get());
            s.debugTools->update(input, {static_cast<float>(viewW), static_cast<float>(viewH)});
            if (s.debugTools->wantsMouse())
            {
                input.mouse = glm::vec2(-1.0e9f);
                input.mouseDown = input.secondaryDown = false;
                input.wheel = glm::vec2(0.0f);
            }
            if (s.debugTools->wantsKeyboard())
            {
                input.text.clear();
                input.keys.clear();
                input.events.clear();
                input.shortcuts.clear();
            }
        }
        // Toujours suivi (un bouton tenu à l'activation n'est pas un nouvel appui) ; transmis seulement si la navigation est active.
        s.gamepadNavigator.apply(s.gamepads.first(), input);
        if (!s.gamepadNavigation)
            input.navigation.clear();
        s.ui->update(input, {static_cast<float>(viewW), static_cast<float>(viewH)});
        s.walkingOverlays = true;
        for (const auto &overlay : s.overlays)
        {
            ui::InputFrame none; // affichage seul : aucune entrée
            none.deltaTime = dt;
            overlay->ui->update(none, {static_cast<float>(viewW), static_cast<float>(viewH)});
        }
        s.walkingOverlays = false;
    }
    if (s.onUi)
        (*std::shared_ptr(s.onUi))(*this, time);

    // 5. Rendu.
    s.applyBlend();                                                         // M10 L7d : keyframes de l'éclairage cuit, si t a changé
    s.system->lights().setRealtimeShadows(s.scene->drawsRealtimeShadows()); // G1400 : un plugin d'ombres a pu être ajouté ou retiré
    const auto beginStart = std::chrono::steady_clock::now();
    auto backbuffer = s.device->beginFrame();
    perfWait += std::chrono::steady_clock::now() - beginStart;
    if (!backbuffer)
    {
        if (backbuffer.error().code == ErrorCode::kBusy)
            return true; // image sautée (fenêtre réduite)
        return std::unexpected(backbuffer.error());
    }
    if (pixelW <= 0 || pixelH <= 0)
    {
        if (auto presented = s.device->present(); !presented && presented.error().code != ErrorCode::kBusy)
            return std::unexpected(presented.error());
        return true;
    }
    const rhi::Extent2D size{static_cast<std::uint32_t>(pixelW), static_cast<std::uint32_t>(pixelH)};
    // G1346 : droit dans l'image de la fenêtre, si personne ne relira l'image composée. Sous OpenGL, le framebuffer de la fenêtre ne
    // prend pas la profondeur de la scène (setRenderIntoOutput).
    bool toWindow = false;
    if (s.window && !cfg.readableOutput && !capturing && s.backend == rhi::Backend::kVulkan)
    {
        const auto desc = s.device->textureDesc(*backbuffer);
        toWindow = desc && desc->format == rhi::Format::kRGBA8Unorm && desc->size.width == size.width && desc->size.height == size.height;
    }
    renderer::RenderTarget *target = nullptr;
    if (!toWindow)
    {
        auto composed = s.ensureComposed(size);
        if (!composed)
            return makeError(composed.error().code, "output target: " + composed.error().message);
        target = *composed;
    }
    const rhi::TextureHandle image = toWindow ? *backbuffer : target->color(0);

    s.camera.setAspect(size.width, size.height);
    s.scene->setOutputResolution(pixelW, pixelH);
    s.scene->setDeltaTime(dt);
    if (auto updated = s.system->update(s.animationsPaused ? 0.0f : dt); !updated)
        return std::unexpected(updated.error());
    (void)s.system->applyCamera(s.camera);      // sans caméra dans la scène : celle de l'application
    if (auto bloomed = s.syncBloom(); !bloomed) // API-40 : avant `beginFrame` (format de la scène)
        return std::unexpected(bloomed.error());
    if (auto followed = s.syncFollowers(); !followed) // G1295 : après tout ce qui peut changer les définitions de la scène
        return std::unexpected(followed.error());

    auto encoder = s.device->createCommandEncoder();
    if (s.gpuTimers)
        s.gpuTimers->setEncoder(encoder.get());       // M10 L9 : les passes de cette image sont mesurées dans son encodeur
    core::Result<> ok = s.system->dispatch(*encoder); // skinning en compute : hors passe, avant beginFrame (A75.2)
    bool dynamicBegun = false;                        // endFrame seulement après un beginFrame (dispatch refusé : aucune mesure ouverte)
    if (ok && s.dynamic) // REN-20 : échelle de rendu de cette image ; mesure GPU de l'image (ou temps CPU sans horodatages)
    {
        if (s.dynamic->enabled() && !s.dynamic->hasGpuTimer())
            (void)s.dynamic->update(time.dt * 1000.0);
        s.dynamic->beginFrame(*s.scene, *encoder);
        dynamicBegun = true;
        if (std::exchange(s.restoreScale, false))
            s.scene->setRenderScale(s.renderScale);
    }
    if (ok)
        ok = s.scene->beginFrame(*encoder, {.clearColor = cfg.clearColor});
    if (ok)
        ok = s.scene->setCamera(s.camera);
    if (ok)
    {
        if (auto drawn = s.system->draw(*s.scene, s.camera); !drawn)
            ok = std::unexpected(drawn.error());
    }
    for (std::size_t i = 0; ok && i < s.modules.size(); ++i)
    {
        if (const auto callback = s.modules[i]->onRender_)
        {
            RenderFrame render{*s.scene, s.camera, *encoder, size};
            ok = (*callback)(*this, render);
        }
    }
    if (ok && s.onRender)
    {
        RenderFrame render{*s.scene, s.camera, *encoder, size};
        ok = s.onRender(*this, render);
    }
    const renderer::UpscaleTarget output{image, rhi::Format::kRGBA8Unorm, size};
    // G1344 : pas de copie « upscale » entre la scène (ou son dernier effet) et `composed`, sauf pour l'image de la capture :
    // scene.png lit la cible de scène.
    s.scene->setRenderIntoOutput(!capturing || s.frame + 1 < cfg.captureFrames);
    if (ok)
        ok = s.scene->endFrame(output);
    else
        s.scene->abortFrame(); // une étape a échoué après beginFrame : l'image est fermée, le prochain frame() peut l'ouvrir
    if (s.dynamic && dynamicBegun)
        s.dynamic->endFrame(*encoder); // fin de la mesure commencée par beginFrame (rien sans mesure)
    if (ok && s.ui)
    {
        renderer::DrawList list;
        s.ui->draw(list);
        for (const auto &overlay : s.overlays)
            overlay->ui->draw(list);
        if (s.debugTools && s.debugTools->isOpen())
            s.debugTools->draw(list); // au-dessus de tout ; fermés : rien
        ok = s.canvas->render(*encoder, list, {image, rhi::Format::kRGBA8Unorm, size}, true);
    }
    if (ok && !toWindow)
        ok = s.scene->blit().copy(*encoder, image, s.scene->blit().linearSampler(), *backbuffer, rhi::Format::kRGBA8Unorm, "app.present");
    if (s.gpuTimers)
        s.gpuTimers->setEncoder(nullptr);
    auto submitted = s.device->submit(std::move(encoder));
    if (s.gpuTimers)
        core::Profiler::Process(); // mesures terminées relevées (sans fenêtre, `Window::newFrame` ne le fait pas)
    if (!ok || !submitted)
    {
        if (auto presented = s.device->present(); !presented)
            LOG_WARNING("present after a failed frame: ", presented.error().message);
        return std::unexpected(!ok ? ok.error() : submitted.error());
    }
    s.publishComposed(target);
    s.outputInWindow = toWindow;
    s.outputSize = size;
    ++s.frame;

    // M10 L7 : cuisson de l'éclairage (`bakeLighting`) : une image de plus ; à la fin, le fichier est écrit.
    if (s.bake)
    {
        ++s.bakeFrames;
        if (s.bake->update())
        {
            auto written = s.finishBake();
            if (!written)
            {
                LOG_ERROR(1, written.error().message);
                std::cerr << written.error().message << '\n';
                s.bakeOk = false;
            }
            // M10 L7d : keyframe suivante, ou fin du keyframed bake.
            if (written && s.bakePath && s.bakeKeyframe + 1 < s.bakePath->keyframes)
                s.placeKeyframe(s.bakeKeyframe + 1);
            else
            {
                s.bakePath.reset();
                if (cfg.bakeLighting)
                    s.quit = true;
            }
        }
    }
    else if (s.bakePath)
    {
        if (auto stepped = s.stepKeyframes(); !stepped)
        {
            LOG_ERROR(1, stepped.error().message);
            std::cerr << stepped.error().message << '\n';
            s.bakeOk = false;
            s.bakePath.reset();
            if (cfg.bakeLighting)
                s.quit = true;
        }
    }
    else if (cfg.bakeLighting && !s.bakeAttempted && s.frame >= ApplicationSettings::kBakeStartFrames)
    {
        const std::string message = "--bake-lighting: nothing was baked after " + std::to_string(s.frame) +
                                    " frames (no global illumination with a volume or a reflection probe, or no baked lighting file "
                                    "declared: Application::bakeLighting, Scene::bakedLighting)";
        LOG_ERROR(1, message);
        std::cerr << message << '\n';
        s.bakeOk = false;
        s.quit = true;
    }

    if (capturing && s.frame >= cfg.captureFrames)
    {
        s.captureAttempted = true;
        if (auto captured = s.capture(); !captured)
        {
            LOG_ERROR(1, captured.error().message);
            std::cerr << captured.error().message << '\n';
            s.captureOk = false;
        }
        s.quit = true;
    }
    // La limite implicite sans fenêtre ne coupe pas une capture ; une limite demandée avant elle est un échec de la capture.
    const std::uint32_t limit =
        cfg.frames != 0 ? cfg.frames : (s.window || capturing || cfg.bakeLighting ? 0u : ApplicationSettings::kDefaultHeadlessFrames);
    if (limit != 0 && s.frame >= limit)
    {
        if (capturing && s.frame < cfg.captureFrames)
        {
            const std::string message = "capture not written: stopped after " + std::to_string(s.frame) +
                                        " frames, before captureFrames (" + std::to_string(cfg.captureFrames) + ")";
            LOG_ERROR(1, message);
            std::cerr << message << '\n';
            s.captureOk = false;
        }
        s.quit = true;
    }

    const auto presentStart = std::chrono::steady_clock::now();
    if (auto presented = s.device->present(); !presented && presented.error().code != ErrorCode::kBusy)
        return std::unexpected(presented.error());
    if (s.perf)
    {
        const auto now = std::chrono::steady_clock::now();
        perfWait += now - presentStart;
        renderer::PerfFrame measured;
        measured.frameMs = std::chrono::duration<double, std::milli>(now - perfStart).count();
        measured.waitMs = std::chrono::duration<double, std::milli>(perfWait).count();
        measured.gpuTimers = gpuTimingsActive();
        s.perf->recordFrame(measured, &s.scene->renderGraph(), *s.device);
        s.perfPending = true; // une mesure de plus : un rapport écrit avant (writePerfReport) est à refaire
        if (s.quit)
        {
            if (auto written = writePerfReport(); !written)
                return std::unexpected(written.error());
        }
    }
    return !s.quit;
}

core::Result<> Application::writePerfReport()
{
    Impl &s = *impl_;
    if (!s.perf)
        return makeError(ErrorCode::kUnsupported, "writePerfReport: no --perf-report file (ApplicationSettings::perfReport)");
    // Mesures GPU des dernières images : le GPU fini, publiées par le Profiler avant d'être lues par `report` (revue de la PR #153).
    s.device->waitIdle();
    if (s.gpuTimers)
        core::Profiler::Process();
    const rhi::Capabilities &caps = s.device->capabilities();
    renderer::PerfReportInfo info;
    info.program = "application";
    info.scene = s.settings.perfScene.empty() ? s.settings.title : s.settings.perfScene;
    info.backend = caps.backend;
    info.device = caps.deviceName;
    info.driver = caps.driverVersion;
    // Taille de la dernière image réussie (toutes sont relevées) ; sans image, la taille demandée.
    info.width = s.outputSize.width > 0 ? s.outputSize.width : static_cast<std::uint32_t>(std::max(s.settings.width, 0));
    info.height = s.outputSize.height > 0 ? s.outputSize.height : static_cast<std::uint32_t>(std::max(s.settings.height, 0));
    info.headless = s.settings.headless;
    info.vsync = s.settings.vsync && !s.settings.headless;
    info.options = s.settings.perfOptions;
    // Tentative faite : pas de seconde écriture automatique des mêmes mesures (une erreur d'écriture est rendue une fois, à
    // l'appelant) ; une nouvelle image relevée la redemande.
    s.perfPending = false;
    if (auto written = renderer::writePerfReport(s.settings.perfReport, s.perf->report(std::move(info), *s.device)); !written)
        return written;
    LOG_INFO("Performance report written to ", s.settings.perfReport.string(), " (", s.perf->measuredFrames(), " measured frames)");
    return {};
}

core::Result<ViewHost *> Application::addOverlay()
{
    Impl &s = *impl_;
    if (!s.ui)
        return makeError(ErrorCode::kUnsupported, "Application::addOverlay: created with settings.ui = false");
    const auto updating = [](const std::unique_ptr<Impl::Overlay> &o) { return o->ui->updating(); };
    if (s.ui->updating() || s.walkingOverlays || std::any_of(s.overlays.begin(), s.overlays.end(), updating))
        return makeError(ErrorCode::kBusy, "Application::addOverlay during Ui::update");
    auto overlay = std::make_unique<Impl::Overlay>();
    overlay->ui = std::make_unique<ui::Ui>(*s.font);
    if (!s.settings.theme.empty())
    {
        if (auto theme = overlay->ui->themes().load(s.resourceDirectory / s.settings.theme); !theme)
            return std::unexpected(theme.error());
    }
    // API-29 : avec le module de jeu, une vue construite par sa bibliothèque (`setRoot`) est reconstruite après chaque version.
    overlay->host = std::make_unique<ViewHost>(*overlay->ui, ViewHostSettings{.game = s.game ? &*s.game : nullptr});
    ViewHost *host = overlay->host.get();
    s.overlays.push_back(std::move(overlay));
    return host;
}

core::Result<ui::debug::DebugTools *> Application::enableDebugTools()
{
    Impl &s = *impl_;
    if (s.debugTools)
        return s.debugTools.get();
    if (!s.ui)
        return makeError(ErrorCode::kUnsupported, "Application::enableDebugTools: created with settings.ui = false");
    if (s.ui->updating() || s.walkingOverlays)
        return makeError(ErrorCode::kBusy, "Application::enableDebugTools during Ui::update");
    auto tools = std::make_unique<ui::debug::DebugTools>(*s.font);
    const fs::path theme = s.settings.theme.empty() ? fs::path("themes/dark.json") : s.settings.theme;
    if (auto loaded = tools->ui().themes().load(s.resourceDirectory / theme); !loaded)
        return makeError(loaded.error().code, "debug tools: " + loaded.error().message);
    if (s.window)
        ui::useSystemClipboard(tools->ui(), *s.window);
    tools->inspectWorld(&s.simulation->world());
    tools->inspect(s.ui.get());
    s.debugTools = std::move(tools);
    return s.debugTools.get();
}

bool Application::disableDebugTools()
{
    Impl &s = *impl_;
    if ((s.ui && (s.ui->updating() || s.walkingOverlays)) || (s.debugTools && s.debugTools->ui().updating()))
        return false; // une commande de la console ne détruit pas les outils qui l'appellent
    s.debugTools.reset();
    return true;
}

ui::debug::DebugTools *Application::debugTools() noexcept { return impl_->debugTools.get(); }

bool Application::removeOverlay(ViewHost *overlay)
{
    if (impl_->walkingOverlays)
        return false;
    for (const auto &o : impl_->overlays)
        if (o->ui->updating())
            return false;
    return std::erase_if(impl_->overlays, [overlay](const std::unique_ptr<Impl::Overlay> &o) { return o->host.get() == overlay; }) != 0;
}

ui::Ui *Application::overlayUi(const ViewHost *overlay) noexcept
{
    for (const auto &o : impl_->overlays)
        if (o->host.get() == overlay)
            return o->ui.get();
    return nullptr;
}

void Application::quit() noexcept { impl_->quit = true; }
bool Application::quitting() const noexcept { return impl_->quit; }
void Application::onUpdate(UpdateCallback callback)
{
    impl_->onUpdate = callback ? std::make_shared<UpdateCallback>(std::move(callback)) : nullptr;
}
void Application::onUi(UiCallback callback) { impl_->onUi = callback ? std::make_shared<UiCallback>(std::move(callback)) : nullptr; }
void Application::onRender(RenderCallback callback) { impl_->onRender = std::move(callback); }
void Application::onFrameStart(UpdateCallback callback)
{
    impl_->onFrameStart = callback ? std::make_shared<UpdateCallback>(std::move(callback)) : nullptr;
}
void Application::onExit(std::function<void(Application &)> callback)
{
    impl_->onExit = callback ? std::make_shared<std::function<void(Application &)>>(std::move(callback)) : nullptr;
}
platform::Gamepads &Application::gamepads() noexcept { return impl_->gamepads; }
void Application::setGamepadNavigation(bool enabled) noexcept { impl_->gamepadNavigation = enabled; }
bool Application::gamepadNavigation() const noexcept { return impl_->gamepadNavigation; }
void Application::pauseSimulation(bool paused) noexcept { impl_->paused = paused; }
bool Application::simulationPaused() const noexcept { return impl_->paused; }
void Application::pauseAnimations(bool paused) noexcept { impl_->animationsPaused = paused; }
void Application::setBloom(BloomMode mode) noexcept { impl_->bloomMode = mode; }
BloomMode Application::bloom() const noexcept { return impl_->bloomMode; }
core::Result<renderer::SsrFeature *> Application::enableReflections()
{
    if (!impl_->scene)
        return makeError(ErrorCode::kInvalidArgument, "enableReflections: no scene renderer (the application is not running)");
    return impl_->addReflections();
}
void Application::removeReflections()
{
    if (impl_->ssr == nullptr || !impl_->scene)
        return;
    impl_->scene->removeFeature(renderer::SsrFeature::kName);
    impl_->ssr = nullptr;
}
renderer::SsrFeature *Application::reflections() noexcept { return impl_->ssr; }

core::Result<> Application::setDepthOfField(std::optional<renderer::DepthOfFieldSettings> settings)
{
    Impl &s = *impl_;
    if (!s.scene)
        return makeError(ErrorCode::kInvalidArgument, "setDepthOfField: the application is not running");
    if (s.settings.depthOfField) // --dof l'emporte
        settings = s.settings.depthOfField;
    if (settings)
    {
        if (auto checked = depthOfFieldSettings(settings->focusDistance, settings->aperture, settings->focalLength); !checked)
            return std::unexpected(checked.error());
    }
    if (!settings)
    {
        if (s.dof != nullptr)
            s.dof->setEnabled(false);
        return {};
    }
    auto added = s.addDepthOfField();
    if (!added)
        return std::unexpected(added.error());
    (*added)->settings() = *settings;
    (*added)->setEnabled(true);
    return {};
}
renderer::DepthOfFieldFeature *Application::depthOfField() noexcept { return impl_->dof; }

core::Result<> Application::setMotionBlur(std::optional<renderer::MotionBlurSettings> settings)
{
    Impl &s = *impl_;
    if (!s.scene)
        return makeError(ErrorCode::kInvalidArgument, "setMotionBlur: the application is not running");
    if (s.settings.motionBlur) // --motion-blur l'emporte (son intensité ; le reste, du programme)
    {
        if (!settings)
            settings = renderer::MotionBlurSettings{};
        settings->shutter = *s.settings.motionBlur;
    }
    if (settings)
    {
        if (auto checked = motionBlurSettings(settings->shutter); !checked)
            return std::unexpected(checked.error());
    }
    if (!settings)
    {
        if (s.motionBlur != nullptr)
            s.motionBlur->setEnabled(false);
        return {};
    }
    auto added = s.addMotionBlur();
    if (!added)
        return std::unexpected(added.error());
    (*added)->settings() = *settings;
    (*added)->setEnabled(true);
    return {};
}
renderer::MotionBlurFeature *Application::motionBlur() noexcept { return impl_->motionBlur; }

core::Result<> Application::setUpscaler(Upscaler upscaler, float renderScale)
{
    Impl &s = *impl_;
    if (!s.scene)
        return makeError(ErrorCode::kInvalidArgument, "setUpscaler: the application is not running");
    upscaler = s.settings.upscaler.value_or(upscaler); // --upscale et --render-scale l'emportent
    renderScale = s.settings.renderScale.value_or(renderScale);
    if (auto checked = checkRenderScale(renderScale); !checked)
        return checked;
    return s.applyUpscaler(upscaler, renderScale);
}
Upscaler Application::upscaler() const noexcept { return impl_->upscaler; }
float Application::renderScale() const noexcept { return impl_->renderScale; }

core::Result<> Application::setDynamicResolution(std::optional<renderer::DynamicResolutionSettings> settings)
{
    Impl &s = *impl_;
    if (!s.scene)
        return makeError(ErrorCode::kInvalidArgument, "setDynamicResolution: the application is not running");
    if (s.settings.dynamicResolution) // --dynamic-resolution l'emporte (son budget ; le reste, du programme)
    {
        if (!settings)
            settings = renderer::DynamicResolutionSettings{};
        settings->targetFrameTimeMs = *s.settings.dynamicResolution;
    }
    if (settings)
    {
        if (auto checked = renderer::DynamicResolution::validate(*settings); !checked)
            return makeError(checked.error().code, "dynamic resolution: " + checked.error().message);
    }
    return s.applyDynamicResolution(settings);
}
const renderer::DynamicResolution *Application::dynamicResolution() const noexcept { return impl_->dynamic ? &*impl_->dynamic : nullptr; }
core::Result<renderer::GiFeature *> Application::enableGlobalIllumination() { return enableGlobalIllumination(renderer::GiSettings{}); }
core::Result<renderer::GiFeature *> Application::enableGlobalIllumination(const renderer::GiSettings &settings)
{
    if (!impl_->scene)
        return makeError(ErrorCode::kInvalidArgument, "enableGlobalIllumination: no scene renderer (the application is not running)");
    return impl_->addGlobalIllumination(settings);
}
void Application::removeGlobalIllumination()
{
    if (impl_->gi == nullptr || !impl_->scene)
        return;
    impl_->bake.reset(); // M10 L7 : la cuisson en cours s'arrête (rien n'est écrit)
    impl_->bakePath.reset();
    impl_->keyframes.clear();
    impl_->keyframeProbes.clear();
    impl_->scene->removeFeature(renderer::GiFeature::kName);
    impl_->gi = nullptr;
}
renderer::GiFeature *Application::globalIllumination() noexcept { return impl_->gi; }

core::Result<std::vector<std::uint32_t>> Application::loadBakedLighting(const std::filesystem::path &file)
{
    Impl &s = *impl_;
    if (!s.scene || !s.system)
        return makeError(ErrorCode::kInvalidArgument, "loadBakedLighting: the application is not running");
    if (s.bake)
        return makeError(ErrorCode::kBusy, "loadBakedLighting: a bake is running");
    auto data = renderer::loadBakedLighting(file);
    if (!data)
        return std::unexpected(data.error());
    std::vector<std::uint32_t> reflectionIds;
    if (data->volume || !data->reflections.empty() || !data->lightmaps) // M10 L7c-7 : un fichier de lightmaps seules : pas de grille
    {
        if (s.gi == nullptr)
        {
            renderer::GiSettings frozen;
            frozen.dynamicUpdates = false; // données cuites seulement : aucune capture, pas besoin du compute
            if (auto added = s.addGlobalIllumination(frozen); !added)
                return std::unexpected(added.error());
        }
        auto ids = renderer::applyBakedLighting(*s.gi, &s.system->lights(), *data);
        if (!ids)
            return makeError(ids.error().code, file.string() + ": " + ids.error().message);
        reflectionIds.assign(ids->begin(), ids->end());
    }
    if (data->lightmaps) // M10 L7c-7 : lues si l'empreinte de la scène est la leur, sinon repli sur les sondes (averti)
    {
        if (auto lit = s.applyLightmaps(*data->lightmaps); !lit)
            return makeError(lit.error().code, file.string() + ": " + lit.error().message);
    }
    else if (s.lightmaps != nullptr) // celles d'un fichier d'avant ne sont plus lues
    {
        s.lightmaps->clear();
        detail::clearLightmapIndices(*s.system);
    }
    s.keyframes.clear(); // M10 L7d : un fichier seul remplace les keyframes
    s.keyframeProbes.clear();
    return reflectionIds;
}

core::Result<std::vector<std::uint32_t>> Application::loadBakedLighting(const std::filesystem::path &file, std::uint32_t keyframes)
{
    Impl &s = *impl_;
    if (!s.scene || !s.system)
        return makeError(ErrorCode::kInvalidArgument, "loadBakedLighting: the application is not running");
    if (s.bake || s.bakePath)
        return makeError(ErrorCode::kBusy, "loadBakedLighting: a bake is running");
    auto data = renderer::loadBakedLightingKeyframes(file, keyframes);
    if (!data)
        return std::unexpected(data.error());
    // M10 L7c-7 × L7d (G1077) : les keyframes sont des sondes seules. Des lightmaps dans un fichier de keyframe (écrit à la main
    // ou renommé) ne sont pas lues : une lightmap ne suit pas une lumière qui bouge.
    std::size_t withLightmaps = 0;
    for (renderer::BakedLighting &keyframe : *data)
    {
        withLightmaps += keyframe.lightmaps ? 1u : 0u;
        keyframe.lightmaps.reset();
    }
    if (withLightmaps > 0)
        LOG_WARNING("loadBakedLighting: ", withLightmaps, " keyframe file(s) of ", file.string(),
                    " hold lightmaps: not read (keyframes are probes only)");
    if (s.gi == nullptr)
    {
        renderer::GiSettings frozen;
        frozen.dynamicUpdates = false; // données cuites seulement : aucune capture, pas besoin du compute
        if (auto added = s.addGlobalIllumination(frozen); !added)
            return std::unexpected(added.error());
    }
    const renderer::KeyframeBlend k = renderer::keyframeBlend(s.blendT, keyframes);
    renderer::BakedLighting first;
    if (auto blended = renderer::blendBakedLighting((*data)[k.first], (*data)[k.second], k.weight, first); !blended)
        return makeError(blended.error().code, file.string() + ": " + blended.error().message);
    auto ids = renderer::applyBakedLighting(*s.gi, &s.system->lights(), first);
    if (!ids)
        return makeError(ids.error().code, file.string() + ": " + ids.error().message);
    if (s.lightmaps != nullptr) // M10 L7c-7 : les lightmaps d'un fichier d'avant ne sont plus lues (repli sur les sondes)
    {
        s.lightmaps->clear();
        detail::clearLightmapIndices(*s.system);
    }
    s.keyframes = std::move(*data);
    s.keyframeProbes = *ids;
    s.blended = std::move(first);
    s.blendDirty = false;
    return std::vector<std::uint32_t>(ids->begin(), ids->end());
}

void Application::setBakedLightingBlend(float t) noexcept
{
    if (std::isnan(t))
        return;
    const float clamped = std::clamp(t, 0.0f, 1.0f);
    if (clamped == impl_->blendT)
        return;
    impl_->blendT = clamped;
    impl_->blendDirty = true;
}
float Application::bakedLightingBlend() const noexcept { return impl_->blendT; }
std::uint32_t Application::bakedKeyframes() const noexcept { return static_cast<std::uint32_t>(impl_->keyframes.size()); }

void Application::clearBakedLighting()
{
    Impl &s = *impl_;
    s.keyframes.clear(); // M10 L7d
    s.keyframeProbes.clear();
    if (s.system)
        s.system->lights().setBakedLighting(renderer::BakedLightingState::kNone);
    if (s.lightmaps != nullptr) // M10 L7c-7 : plus aucune lightmap lue
    {
        s.lightmaps->clear();
        if (s.system)
            detail::clearLightmapIndices(*s.system);
    }
    if (s.gi == nullptr || s.bake)
        return;
    s.gi->clearVolume();
    renderer::GiSettings settings = s.gi->settings();
    settings.dynamicUpdates = s.giDynamic && s.gi->canCapture();
    if (auto r = s.gi->setSettings(settings); !r)
        LOG_WARNING("clearBakedLighting: ", r.error().message);
}

core::Result<> Application::bakeLighting(const std::filesystem::path &file)
{
    return bakeLighting(file, bakeSettings(impl_->settings.bakeQuality));
}

core::Result<> Application::bakeLighting(const std::filesystem::path &file, const renderer::GiBakeSettings &settings)
{
    Impl &s = *impl_;
    if (s.bake || s.bakePath)
        return makeError(ErrorCode::kBusy, "bakeLighting: a bake is already running");
    // M10 L7c-7 : les lightmaps des objets qui contribuent, préparées sur la scène de cet instant, cuites à la fin (nul : aucune).
    std::unique_ptr<detail::LightmapBakeJob> lightmapJob;
    if (s.system)
    {
        s.lightmapGeometries.prune(s.resources);
        lightmapJob = detail::prepareLightmapBake(*s.system, s.resources, s.lightmapGeometries, lightmapSettings());
    }
    if ((s.gi == nullptr && !lightmapJob) || !s.system)
        return makeError(ErrorCode::kUnsupported, "bakeLighting: no global illumination (enableGlobalIllumination first)");
    renderer::LightManager &lights = s.system->lights();
    std::size_t realtime = 0;
    for (const renderer::Light &light : lights.lights())
        realtime += renderer::lightBakeRole(light.mobility, light.shadowMode) == renderer::LightBakeRole::kNone ? 1u : 0u;
    std::optional<renderer::GiBake> bake;
    if (s.gi != nullptr)
    {
        auto began = renderer::GiBake::begin(*s.gi, lights, settings);
        if (!began && !(lightmapJob && began.error().code == ErrorCode::kInvalidArgument))
            return makeError(began.error().code, "bakeLighting: " + began.error().message);
        if (began)
            bake.emplace(std::move(*began));
        else
            LOG_INFO("bakeLighting: lightmaps only (", began.error().message, ")");
    }
    if (realtime > 0)
        LOG_WARNING("bakeLighting: ", realtime,
                    " real-time (Dynamic) light(s) are not baked: make them Mixed or Baked to bake their light");
    s.bakeFile = file;
    s.bakeStarted = std::chrono::steady_clock::now();
    s.bakeFrames = 0;
    s.bakeAttempted = true;
    s.lightmapJob = std::move(lightmapJob);
    if (!bake) // M10 L7c-7 : lightmaps seules : cuites et écrites tout de suite, sans image de plus
    {
        LOG_INFO("Baking the lightmaps into ", file.string());
        renderer::BakedLighting data;
        auto written = s.bakeLightmapsInto(data);
        if (written)
            written = s.writeBaked(data);
        if (s.settings.bakeLighting)
            s.quit = true;
        if (!written)
            s.bakeOk = false;
        return written;
    }
    const std::uint32_t planned = bake->plannedFrames();
    s.bake.emplace(std::move(*bake));
    LOG_INFO("Baking the lighting into ", file.string(), " (about ", planned, " frames)");
    return {};
}

core::Result<> Application::bakeLighting(const std::filesystem::path &file, const renderer::GiBakeSettings &settings,
                                         const BakedLightPath &path)
{
    Impl &s = *impl_;
    if (s.bake || s.bakePath)
        return makeError(ErrorCode::kBusy, "bakeLighting: a bake is already running");
    if (s.gi == nullptr || !s.system)
        return makeError(ErrorCode::kUnsupported, "bakeLighting: no global illumination (enableGlobalIllumination first)");
    if (!s.gi->canCapture())
        return makeError(ErrorCode::kUnsupported, "bakeLighting: this device cannot capture probes (no compute shaders)");
    if (auto valid = path.validate(); !valid)
        return valid;
    const LightComponent *light = std::as_const(s.simulation->world()).get(path.light, s.system->types().light);
    if (light == nullptr)
        return makeError(ErrorCode::kInvalidArgument, "bakeLighting: the light of the path is not a light (no LightComponent)");
    if (light->lightMode == renderer::LightBakeRole::kNone)
        return makeError(ErrorCode::kInvalidArgument,
                         "bakeLighting: the light of the path is Realtime: nothing of it is baked (make it Baked or Mixed)");
    // M10 L7c-7 × L7d (G1077) : un keyframed bake ne cuit que les sondes ; les objets qui contribuent n'ont pas de lightmap
    // (ils lisent les sondes, comme sans `setContributeGI`).
    s.lightmapJob.reset();
    s.lightmapGeometries.prune(s.resources);
    const std::size_t receivers = detail::gatherLightmapContributors(*s.system, s.resources, s.lightmapGeometries).receivers;
    if (receivers > 0)
        LOG_WARNING("bakeLighting: a light on a path: the keyframes are probes only, ", receivers,
                    " object(s) that contribute get no lightmap (they read the probes)");
    s.bakePath = path;
    s.bakePathSettings = settings;
    s.bakePathSettings.startEmpty = true; // keyframes indépendantes l'une de l'autre
    s.bakeBase = file;
    s.bakeAttempted = true;
    s.placeKeyframe(0);
    LOG_INFO("Baking the lighting into ", path.keyframes, " keyframes of ", file.string(), " (a light on a path)");
    return {};
}

void Application::setLightmapSettings(const renderer::LightmapSettings &settings)
{
    if (auto valid = settings.validate(); !valid)
    {
        LOG_WARNING("setLightmapSettings: ", valid.error().message, " (settings not changed)");
        return;
    }
    impl_->lightmapSettings = settings;
}

renderer::LightmapSettings Application::lightmapSettings() const
{
    const ApplicationSettings &cfg = impl_->settings;
    if (!impl_->lightmapSettings || cfg.bakeQualityGiven)
    {
        renderer::LightmapSettings preset = renderer::LightmapSettings::fromQuality(lightmapQuality(cfg.bakeQuality));
        if (impl_->lightmapSettings) // --bake-quality : le préréglage de l'option, la densité et le traceur du programme
        {
            preset.texelsPerUnit = impl_->lightmapSettings->texelsPerUnit;
            preset.lightmapper = impl_->lightmapSettings->lightmapper;
        }
        if (cfg.lightmapper) // M10 bis L14 : --lightmapper
            preset.lightmapper = *cfg.lightmapper;
        return preset;
    }
    renderer::LightmapSettings settings = *impl_->lightmapSettings;
    if (cfg.lightmapper)
        settings.lightmapper = *cfg.lightmapper;
    return settings;
}

renderer::LightmapFeature *Application::lightmaps() noexcept { return impl_->lightmaps; }

bool Application::bakingLighting() const noexcept { return impl_->bake.has_value() || impl_->bakePath.has_value(); }
bool Application::bloomActive() const noexcept { return impl_->bloomOn; }
bool Application::animationsPaused() const noexcept { return impl_->animationsPaused; }

scene::World &Application::world() noexcept { return impl_->simulation->world(); }
sim::Simulation &Application::simulation() noexcept { return *impl_->simulation; }
const RenderComponentTypes &Application::components() const noexcept { return impl_->system->types(); }
renderer::Camera &Application::camera() noexcept { return impl_->camera; }

namespace
{
template <typename T>
scene::Entity spawnWith(scene::World &world, scene::ComponentType<T> type, const T &component, const scene::Transform &transform)
{
    const scene::Entity entity = world.create();
    if (auto placed = world.setTransform(entity, transform); !placed || world.add(entity, type, component) == nullptr)
    {
        (void)world.destroy(entity);
        return scene::kNullEntity;
    }
    return entity;
}
} // namespace

scene::Entity Application::spawn(const MeshRenderer &component, const scene::Transform &transform)
{
    return spawnWith(world(), components().mesh, component, transform);
}
scene::Entity Application::spawn(const LightComponent &component, const scene::Transform &transform)
{
    return spawnWith(world(), components().light, component, transform);
}
scene::Entity Application::spawn(const CameraComponent &component, const scene::Transform &transform)
{
    return spawnWith(world(), components().camera, component, transform);
}
scene::Entity Application::spawn(const AnimatedModelComponent &component, const scene::Transform &transform)
{
    return spawnWith(world(), components().animatedModel, component, transform);
}

core::Handle<renderer::Mesh> Application::addMesh(renderer::Mesh mesh)
{
    return impl_->resources.meshes.add(std::make_unique<renderer::Mesh>(std::move(mesh)));
}

core::Result<core::Handle<renderer::Mesh>> Application::addMesh(const renderer::MeshData &data)
{
    auto mesh = impl_->meshPool.create(*impl_->device, data);
    if (!mesh)
        return std::unexpected(mesh.error());
    return addMesh(std::move(*mesh));
}

core::Result<core::Handle<renderer::Mesh>> Application::addMesh(const renderer::MeshBuilder &builder)
{
    auto data = builder.build();
    if (!data)
        return std::unexpected(data.error());
    auto mesh = impl_->meshPool.create(*impl_->device, *data); // G1464 : les formes de même topologie se dessinent ensemble
    if (!mesh)
        return std::unexpected(mesh.error());
    const core::Handle<renderer::Mesh> handle = addMesh(std::move(*mesh));
    impl_->lightmapGeometries.add(handle, detail::lightmapGeometryOf(builder)); // M10 L7c-7 : avec UV2 seulement
    return handle;
}

core::Result<std::shared_ptr<renderer::PbrMaterial>> Application::createMaterial(const renderer::PbrMaterialDesc &desc)
{
    auto loader = modelLoader();
    if (!loader)
        return std::unexpected(loader.error());
    return renderer::PbrMaterial::create(*impl_->device, desc, (*loader)->defaults(), impl_->shadows);
}

core::Result<core::Handle<renderer::Mesh>> Application::addMesh(const renderer::MeshBuilder &builder,
                                                                const renderer::PbrMaterialDesc &material)
{
    if (builder.layout() != renderer::MeshLayout::kPbr)
        return makeError(ErrorCode::kInvalidArgument, "Application::addMesh: a material needs the PBR layout (MeshLayout::kPbr)");
    auto loader = modelLoader();
    if (!loader)
        return std::unexpected(loader.error());
    // G1461 : le groupe d'un matériau identique est partagé tant qu'aucun ne change (le maillage suit son matériau).
    auto created = (*loader)->geometry().materials().create(*impl_->device, material, (*loader)->defaults(), impl_->shadows);
    if (!created)
        return std::unexpected(created.error());
    auto data = builder.build();
    if (!data)
        return std::unexpected(data.error());
    auto mesh = impl_->meshPool.create(*impl_->device, *data); // G1464 : les formes de même topologie se dessinent ensemble
    if (!mesh)
        return std::unexpected(mesh.error());
    mesh->setMaterial(std::move(*created));
    const core::Handle<renderer::Mesh> handle = addMesh(std::move(*mesh));
    impl_->lightmapGeometries.add(handle, detail::lightmapGeometryOf(builder)); // M10 L7c-7 : avec UV2 seulement
    return handle;
}

renderer::Mesh *Application::mesh(core::Handle<renderer::Mesh> handle) noexcept { return impl_->resources.meshes.get(handle); }

core::Result<> Application::followSceneDefines(core::Handle<renderer::Mesh> handle)
{
    Impl &s = *impl_;
    if (s.shadows == nullptr)
        return {};
    if (s.resources.meshes.get(handle) == nullptr)
        return makeError(ErrorCode::kNotFound, "followSceneDefines: unknown mesh");
    // Les maillages déjà suivis passent d'abord aux définitions courantes : le nouveau, compilé avec elles, est alors à jour comme eux.
    // Un échec ici vient des maillages déjà suivis, pas de celui-ci : il est journalisé et l'inscription continue (sinon l'appelant
    // retirerait une forme neuve pour une panne qui ne la concerne pas, revue de la PR #170).
    if (auto synced = s.syncFollowers(); !synced)
        LOG_WARNING("followSceneDefines: followed meshes not updated: ", synced.error().message);
    if (s.followers.empty())
        s.followedRevision = s.scene->revision();
    // Programmes trouvés à l'inscription (compilés par l'appelant avec les définitions courantes) : ceux que l'application suit.
    const renderer::Mesh &mesh = *s.resources.meshes.get(handle);
    Impl::Follower follower{handle, mesh.program(), mesh.instancedProgram(), mesh.lightmapProgram()};
    if (auto known = std::ranges::find(s.followers, handle, &Impl::Follower::mesh); known != s.followers.end())
        *known = std::move(follower);
    else
        s.followers.push_back(std::move(follower));
    return {};
}

core::Result<assets::ModelLoader *> Application::modelLoader()
{
    if (!impl_->loader)
    {
        auto loader = assets::ModelLoader::create(*impl_->context);
        if (!loader)
            return std::unexpected(loader.error());
        impl_->loader = std::make_unique<assets::ModelLoader>(std::move(*loader));
    }
    return impl_->loader.get();
}

core::Result<core::Handle<anim::AnimatedModel>> Application::loadAnimatedModel(const fs::path &path)
{
    return loadAnimatedModel(path, anim::AnimatedModelOptions{});
}

core::Result<core::Handle<anim::AnimatedModel>> Application::loadAnimatedModel(const fs::path &path,
                                                                               const anim::AnimatedModelOptions &options)
{
    auto loader = modelLoader();
    if (!loader)
        return std::unexpected(loader.error());
    anim::AnimatedModelOptions withShadows = options;
    if (withShadows.render.shadows == nullptr)
        withShadows.render.shadows = impl_->shadows;
    auto model = anim::AnimatedModel::create(*impl_->context, **loader, path, withShadows);
    if (!model)
        return std::unexpected(model.error());
    return impl_->resources.animatedModels.add(std::move(*model));
}

core::Result<core::Handle<anim::AnimatedModel>> Application::addAnimatedModel(assets::Model model)
{
    return addAnimatedModel(std::make_shared<const assets::Model>(std::move(model)));
}

core::Result<core::Handle<anim::AnimatedModel>> Application::addAnimatedModel(std::shared_ptr<const assets::Model> model)
{
    auto loader = modelLoader();
    if (!loader)
        return std::unexpected(loader.error());
    anim::AnimatedModelOptions options;
    options.render.shadows = impl_->shadows;
    auto created = anim::AnimatedModel::create(*impl_->context, **loader, std::move(model), options);
    if (!created)
        return std::unexpected(created.error());
    return impl_->resources.animatedModels.add(std::move(*created));
}

anim::AnimatedModel *Application::animatedModel(core::Handle<anim::AnimatedModel> handle) noexcept
{
    return impl_->resources.animatedModels.get(handle);
}

SceneResources &Application::resources() noexcept { return impl_->resources; }
fs::path Application::resourcePath(const fs::path &relative) const { return impl_->resourceDirectory / relative; }

rhi::Device &Application::device() noexcept { return *impl_->device; }
rhi::Backend Application::backend() const noexcept { return impl_->backend; }
bool Application::fellBack() const noexcept { return impl_->fellBack; }
const renderer::RenderContext &Application::renderContext() const noexcept { return *impl_->context; }
renderer::SceneRenderer &Application::scene() noexcept { return *impl_->scene; }
bool Application::gpuTimingsActive() const noexcept
{
    // Ses minuteries, encore celles du Profiler, et le commutateur global allumé (éteint : `ProfileGPU` mesure sur le CPU).
    return impl_->gpuTimers != nullptr && core::Profiler::GetGpuTimerFactory() == impl_->gpuTimers.get() &&
           core::Profiler::GpuTimingsEnabled();
}
renderer::ShadowFeature *Application::shadows() noexcept { return impl_->shadows; }
renderer::LightManager &Application::lights() noexcept { return impl_->system->lights(); }
SceneRenderSystem &Application::sceneSystem() noexcept { return *impl_->system; }
bool Application::hasUi() const noexcept { return impl_->ui != nullptr; }
core::Result<> Application::canSetView() const
{
    if (!hasUi())
        return makeError(ErrorCode::kUnsupported, "Application::setView: created with settings.ui = false");
    if (impl_->views == nullptr) // le jeu, qui recharge les vues, n'est pas encore là
        return makeError(ErrorCode::kInvalidArgument,
                         "Application::setView: too early in the start of a module, call it from its onUpdate");
    return {};
}
ui::Ui &Application::ui() noexcept
{
    ENGINE_ASSERT(impl_->ui != nullptr, "Application::ui: created with settings.ui = false");
    return *impl_->ui;
}
ViewHost &Application::views() noexcept
{
    ENGINE_ASSERT(impl_->views != nullptr, "Application::views: created with settings.ui = false");
    return *impl_->views;
}
platform::Window *Application::window() noexcept { return impl_->window.get(); }
GameModule *Application::game() noexcept { return impl_->game ? &*impl_->game : nullptr; }
const ApplicationSettings &Application::settings() const noexcept { return impl_->settings; }
rhi::Extent2D Application::outputSize() const noexcept { return impl_->outputSize; }
std::uint64_t Application::frameIndex() const noexcept { return impl_->frame; }

core::Result<renderer::Image> Application::readOutput()
{
    if (impl_->outputInWindow)
        return makeError(
            ErrorCode::kUnsupported,
            "Application::readOutput: the last frame was drawn straight into the window (ApplicationSettings::readableOutput)");
    if (!impl_->composed.valid() || impl_->frame == 0)
        return makeError(ErrorCode::kNotFound, "Application::readOutput: no frame rendered yet");
    return renderer::readImage(*impl_->device, impl_->composed.color(0));
}

} // namespace orosmo::app
