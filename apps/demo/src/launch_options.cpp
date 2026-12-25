#include "launch_options.hpp"

#include <orosmo/app/application.hpp> // REN-20 : bornes des effets de caméra, les mêmes que l'API simple
#include <orosmo/core/parse.hpp>
#include <orosmo/rhi/device.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <limits>
#include <istream>
#include <ostream>
#include <string>
#include <utility>

namespace demo
{

namespace
{

using orosmo::core::ErrorCode;
using orosmo::core::makeError;
using orosmo::rhi::Backend;

// Ordre d'affichage (menu, liste) : OpenGL d'abord, c'est le défaut.
constexpr std::array<Backend, 3> kAllBackends = {Backend::kOpenGL, Backend::kVulkan, Backend::kMetal};
constexpr std::array<std::string_view, 4> kValidThemes = {"dark", "light", "framed", "argile"};
constexpr std::array<std::string_view, 7> kValidTabs = {"scene", "widgets", "controls", "color", "windows", "layout", "themes"};
constexpr std::uint32_t kMinWidth = 640;
constexpr std::uint32_t kMinHeight = 400;
constexpr std::uint32_t kMaxDimension = 16384;

bool equalsIgnoreCase(std::string_view left, std::string_view right) noexcept
{
    return left.size() == right.size() && std::equal(left.begin(), left.end(), right.begin(), [](char a, char b)
                                                     { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); });
}

// Entier décimal non signé occupant toute la chaîne, au plus `maximum` ; rien sinon (signe, texte, dépassement).
std::optional<std::uint32_t> parseUnsigned(std::string_view text, std::uint32_t maximum) noexcept
{
    std::uint32_t value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (text.empty() || error != std::errc{} || end != text.data() + text.size() || value > maximum)
    {
        return std::nullopt;
    }
    return value;
}

std::optional<std::uint64_t> parseUnsigned64(std::string_view text, std::uint64_t maximum) noexcept
{
    std::uint64_t value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (text.empty() || error != std::errc{} || end != text.data() + text.size() || value > maximum)
    {
        return std::nullopt;
    }
    return value;
}

template <std::size_t N> std::optional<std::string_view> matchToken(std::string_view value, const std::array<std::string_view, N> &allowed) noexcept
{
    for (const std::string_view candidate : allowed)
    {
        if (equalsIgnoreCase(value, candidate))
        {
            return candidate;
        }
    }
    return std::nullopt;
}

std::string joinBackendNames()
{
    std::string names;
    for (const Backend api : kAllBackends)
    {
        if (!names.empty())
        {
            names += ", ";
        }
        names += backendDisplayName(api);
    }
    return names;
}

// M10 L9 : options on|off des effets de --scene lighting (--soft-shadows est lue à part : elle sert aussi à la cour).
struct LightingEffectFlag
{
    std::string_view flag;
    bool LightingEffects::*member = nullptr;
};
constexpr LightingEffectFlag kLightingEffectFlags[] = {
    {"--point-shadows", &LightingEffects::pointShadows},
    {"--area-lights", &LightingEffects::areaLights},
    {"--ssr", &LightingEffects::reflections},
    {"--emissive-lighting", &LightingEffects::emissiveLighting},
    {"--gi", &LightingEffects::globalIllumination},
    {"--baked-lighting", &LightingEffects::bakedLighting},
    {"--dedicated-shadows", &LightingEffects::dedicatedShadows},
    {"--gi-volumes", &LightingEffects::giVolumes},
    {"--gi-cascades", &LightingEffects::giCascades},
    {"--area-shadows", &LightingEffects::areaShadows},
    {"--half-gi", &LightingEffects::halfGi},
    {"--half-shadows", &LightingEffects::halfShadows},
    {"--half-area-lights", &LightingEffects::halfAreaLights},
    {"--half-exact-edges", &LightingEffects::halfExactEdges},
    {"--glass", &LightingEffects::glass},
};

// L'option de `argument` (« --gi », « --gi=off »), sinon un membre nul.
LightingEffectFlag lightingEffectOption(std::string_view argument) noexcept
{
    for (const LightingEffectFlag &option : kLightingEffectFlags)
    {
        if (argument == option.flag || (argument.size() > option.flag.size() && argument.starts_with(option.flag) && argument[option.flag.size()] == '='))
        {
            return option;
        }
    }
    return {};
}

} // namespace

std::string_view backendDisplayName(Backend api) noexcept
{
    switch (api)
    {
        case Backend::kOpenGL: return "OpenGL";
        case Backend::kVulkan: return "Vulkan";
        case Backend::kMetal: return "Metal";
    }
    return "Unknown";
}

std::optional<Backend> parseBackend(std::string_view value) noexcept
{
    if (equalsIgnoreCase(value, "opengl") || equalsIgnoreCase(value, "gl"))
    {
        return Backend::kOpenGL;
    }
    if (equalsIgnoreCase(value, "vulkan") || equalsIgnoreCase(value, "vk"))
    {
        return Backend::kVulkan;
    }
    if (equalsIgnoreCase(value, "metal"))
    {
        return Backend::kMetal;
    }
    return std::nullopt;
}

std::optional<LightingMode> parseLightingMode(std::string_view value) noexcept
{
    std::string lower(value);
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (lower == "forward")
    {
        return LightingMode::kForward;
    }
    if (lower == "forwardplus" || lower == "forward+")
    {
        return LightingMode::kForwardPlus;
    }
    return std::nullopt;
}

std::optional<ShadowQuality> parseShadowQuality(std::string_view value) noexcept
{
    constexpr std::pair<std::string_view, ShadowQuality> kQualities[] = {{"low", ShadowQuality::kLow}, {"medium", ShadowQuality::kMedium}, {"high", ShadowQuality::kHigh}};
    for (const auto &[name, quality] : kQualities)
    {
        if (equalsIgnoreCase(value, name))
        {
            return quality;
        }
    }
    return std::nullopt;
}

std::string_view shadowQualityName(ShadowQuality quality) noexcept
{
    switch (quality)
    {
    case ShadowQuality::kLow:
        return "low";
    case ShadowQuality::kMedium:
        return "medium";
    case ShadowQuality::kHigh:
        break;
    }
    return "high";
}

orosmo::renderer::ShadowSettings shadowSettingsForQuality(ShadowQuality quality) noexcept
{
    orosmo::renderer::ShadowSettings settings{};
    switch (quality)
    {
    case ShadowQuality::kLow:
        settings.cascadeResolution = 256;
        settings.cascadeCount = 2;
        settings.atlasSize = 1024;
        settings.spotResolution = 256;
        settings.pcfRadius = 0;
        settings.maxDistance = 40.0f;
        settings.cascadeUpdateInterval = {1, 4, 8, 16};
        settings.maxViewUpdatesPerFrame = 4;
        break;
    case ShadowQuality::kMedium:
        settings.cascadeResolution = 512;
        settings.cascadeCount = 3;
        settings.atlasSize = 2048;
        settings.spotResolution = 512;
        settings.pcfRadius = 1;
        settings.maxDistance = 60.0f;
        settings.cascadeUpdateInterval = {1, 2, 4, 8};
        settings.maxViewUpdatesPerFrame = 6;
        break;
    case ShadowQuality::kHigh:
        break; // réglages du moteur
    }
    return settings;
}

bool sameShadowSettings(const orosmo::renderer::ShadowSettings &left, const orosmo::renderer::ShadowSettings &right) noexcept
{
    return left.atlasSize == right.atlasSize && left.minTileSize == right.minTileSize && left.cascadeCount == right.cascadeCount &&
           left.cascadeResolution == right.cascadeResolution && left.maxDistance == right.maxDistance && left.splitLambda == right.splitLambda &&
           left.fadeFraction == right.fadeFraction && left.depthExtension == right.depthExtension && left.cascadeUpdateInterval == right.cascadeUpdateInterval &&
           left.maxViewUpdatesPerFrame == right.maxViewUpdatesPerFrame && left.pcfRadius == right.pcfRadius && left.constantBias == right.constantBias &&
           left.slopeBias == right.slopeBias && left.normalOffset == right.normalOffset && left.spotResolution == right.spotResolution &&
           left.maxSpotShadows == right.maxSpotShadows;
}

std::string_view shadowQualityLabel(const orosmo::renderer::ShadowSettings &settings) noexcept
{
    for (const ShadowQuality quality : {ShadowQuality::kLow, ShadowQuality::kMedium, ShadowQuality::kHigh})
    {
        if (sameShadowSettings(settings, shadowSettingsForQuality(quality)))
        {
            return shadowQualityName(quality);
        }
    }
    return "custom";
}

std::optional<UiMode> parseUiMode(std::string_view value) noexcept
{
    if (equalsIgnoreCase(value, "off"))
    {
        return UiMode::kOff;
    }
    if (equalsIgnoreCase(value, "hud"))
    {
        return UiMode::kHud;
    }
    if (equalsIgnoreCase(value, "full"))
    {
        return UiMode::kFull;
    }
    return std::nullopt;
}

std::optional<HudLevel> parseHudLevel(std::string_view value) noexcept
{
    for (const HudLevel level : {HudLevel::kOff, HudLevel::kFps, HudLevel::kFull, HudLevel::kGraph})
    {
        if (equalsIgnoreCase(value, hudLevelName(level)))
        {
            return level;
        }
    }
    return std::nullopt;
}

HudLevel nextHudLevel(HudLevel level) noexcept
{
    switch (level)
    {
    case HudLevel::kOff:
        return HudLevel::kFps;
    case HudLevel::kFps:
        return HudLevel::kFull;
    case HudLevel::kFull:
        return HudLevel::kGraph;
    case HudLevel::kGraph:
        break;
    }
    return HudLevel::kOff;
}

std::string_view hudLevelName(HudLevel level) noexcept
{
    switch (level)
    {
    case HudLevel::kOff:
        return "off";
    case HudLevel::kFps:
        return "fps";
    case HudLevel::kFull:
        return "full";
    case HudLevel::kGraph:
        break;
    }
    return "graph";
}

std::string_view postModeName(PostMode mode) noexcept
{
    switch (mode)
    {
    case PostMode::kNone:
        return "none";
    case PostMode::kHdr:
        return "hdr";
    case PostMode::kBloom:
        return "bloom";
    case PostMode::kFull:
        break;
    }
    return "full";
}

std::optional<PostMode> parsePostMode(std::string_view value) noexcept
{
    constexpr std::pair<const char *, PostMode> kModes[] = {{"none", PostMode::kNone}, {"hdr", PostMode::kHdr}, {"bloom", PostMode::kBloom}, {"full", PostMode::kFull}};
    for (const auto &[name, mode] : kModes)
    {
        if (equalsIgnoreCase(value, name))
        {
            return mode;
        }
    }
    return std::nullopt;
}

std::optional<GpuTimingsMode> parseGpuTimingsMode(std::string_view value) noexcept
{
    for (const GpuTimingsMode mode : {GpuTimingsMode::kAuto, GpuTimingsMode::kOn, GpuTimingsMode::kOff})
    {
        if (equalsIgnoreCase(value, gpuTimingsModeName(mode)))
        {
            return mode;
        }
    }
    return std::nullopt;
}

std::string_view gpuTimingsModeName(GpuTimingsMode mode) noexcept
{
    switch (mode)
    {
    case GpuTimingsMode::kAuto:
        return "auto";
    case GpuTimingsMode::kOn:
        return "on";
    case GpuTimingsMode::kOff:
        return "off";
    }
    return "auto";
}

bool gpuTimingsWanted(GpuTimingsMode mode, UiMode uiMode, HudLevel level) noexcept
{
    if (mode != GpuTimingsMode::kAuto)
    {
        return mode == GpuTimingsMode::kOn;
    }
    return uiMode != UiMode::kOff && (level == HudLevel::kFull || level == HudLevel::kGraph);
}

orosmo::renderer::FramePacing framePacingFor(const LaunchOptions &options) noexcept
{
    using orosmo::renderer::FramePacingMode;
    if (options.fpsLimit > 0)
    {
        return {FramePacingMode::kLimited, static_cast<int>(options.fpsLimit)};
    }
    return {options.vsync ? FramePacingMode::kVSync : FramePacingMode::kUnlimited, 60};
}

orosmo::core::Result<LaunchOptions> parseLaunchOptions(int argc, const char *const *argv)
{
    LaunchOptions options;
    bool simSeedGiven = false;
    bool sceneDepthGiven = false; // ces trois réglages ne se donnent qu'avec leur effet
    bool stableClipGiven = false;
    bool onOutputGiven = false;
    bool perfFramesGiven = false; // M10 bis L15
    bool simStepsGiven = false;
    std::string_view lightingOptionGiven; // M10 L9 : dernière option propre à --scene lighting (exige la scène)
    for (int index = 1; index < argc; ++index)
    {
        const std::string argument(argv[index]);
        // Valeur de l'option courante (argument suivant), ou rien s'il manque.
        auto next = [&]() -> std::optional<std::string>
        {
            if (index + 1 >= argc)
            {
                return std::nullopt;
            }
            return std::string(argv[++index]);
        };
        auto matchOption = [&](std::string_view flag, std::optional<std::string> &outValue) -> bool
        {
            if (argument == flag)
            {
                outValue = next();
                return true;
            }
            if (argument.size() > flag.size() && argument.starts_with(flag) && argument[flag.size()] == '=')
            {
                outValue = argument.substr(flag.size() + 1);
                return true;
            }
            return false;
        };

        std::optional<std::string> value;
        if (argument == "--help" || argument == "-h")
        {
            options.showHelp = true;
        }
        else if (argument == "--list-apis")
        {
            options.listApis = true;
        }
        else if (argument == "--vsync" || argument.starts_with("--vsync="))
        {
            // « --vsync » seul = on ; « --vsync on|off » ou « --vsync=on|off ».
            std::optional<std::string> state;
            if (argument.size() > 7)
            {
                state = argument.substr(8);
            }
            else if (index + 1 < argc && (equalsIgnoreCase(argv[index + 1], "on") || equalsIgnoreCase(argv[index + 1], "off")))
            {
                state = std::string(argv[++index]);
            }
            options.vsync = !state || !equalsIgnoreCase(*state, "off");
            if (state && !equalsIgnoreCase(*state, "on") && !equalsIgnoreCase(*state, "off"))
            {
                return makeError(ErrorCode::kInvalidArgument, "Invalid value for --vsync (expected on|off): " + *state);
            }
            options.vsyncExplicit = true;
        }
        else if (matchOption("--fps-limit", value))
        {
            if (!value)
            {
                return makeError(ErrorCode::kInvalidArgument, "Missing value after --fps-limit");
            }
            const auto limit = parseUnsigned(*value, 1000U);
            if (!limit || (*limit != 0 && *limit < 10))
            {
                return makeError(ErrorCode::kInvalidArgument, "Invalid value for --fps-limit (0 for no limit, or 10 to 1000): " + *value);
            }
            options.fpsLimit = *limit;
        }
        else if (matchOption("--direct-present", value))
        {
            if (!value || (!equalsIgnoreCase(*value, "on") && !equalsIgnoreCase(*value, "off")))
            {
                return makeError(ErrorCode::kInvalidArgument, "Invalid value for --direct-present (expected on|off): " + value.value_or(""));
            }
            options.directPresentation = equalsIgnoreCase(*value, "on");
        }
        else if (matchOption("--frames-in-flight", value))
        {
            const auto count = value ? parseUnsigned(*value, orosmo::rhi::kMaxFramesInFlight) : std::nullopt;
            if (!count || *count == 0)
            {
                return makeError(ErrorCode::kInvalidArgument, "Invalid value for --frames-in-flight (1 to 3): " + value.value_or(""));
            }
            options.framesInFlight = *count;
        }
        else if (matchOption("--graph-cache", value))
        {
            if (!value || (!equalsIgnoreCase(*value, "on") && !equalsIgnoreCase(*value, "off")))
            {
                return makeError(ErrorCode::kInvalidArgument, "Invalid value for --graph-cache (expected on|off): " + value.value_or(""));
            }
            options.graphCache = equalsIgnoreCase(*value, "on");
        }
        else if (matchOption("--gpu-timings", value))
        {
            if (!value)
            {
                return makeError(ErrorCode::kInvalidArgument, "Missing value after --gpu-timings");
            }
            const auto mode = parseGpuTimingsMode(*value);
            if (!mode)
            {
                return makeError(ErrorCode::kInvalidArgument, "Unknown --gpu-timings value (expected auto|on|off): " + *value);
            }
            options.gpuTimings = *mode;
            options.gpuTimingsGiven = true;
        }
        else if (argument == "--headless")
        {
            options.headless = true;
        }
        else if (argument == "--debug-tools")
        {
            options.debugTools = true;
        }
        else if (argument == "--strict-backend")
        {
            options.strictBackend = true;
        }
        else if (argument == "--choose-api")
        {
            options.chooseApiInteractively = true;
        }
        else if (matchOption("--api", value) || matchOption("--backend", value))
        {
            const std::string flag = argument.starts_with("--backend") ? "--backend" : "--api";
            if (!value)
            {
                return makeError(ErrorCode::kInvalidArgument, "Missing value after " + flag);
            }
            const auto api = parseBackend(*value);
            if (!api)
            {
                return makeError(ErrorCode::kInvalidArgument, "Unknown graphics API: " + *value);
            }
            options.api = *api;
            options.apiExplicitlyRequested = true;
        }
        else if (matchOption("--ui", value))
        {
            if (!value)
            {
                return makeError(ErrorCode::kInvalidArgument, "Missing value after --ui");
            }
            const auto uiMode = parseUiMode(*value);
            if (!uiMode)
            {
                return makeError(ErrorCode::kInvalidArgument, "Unknown UI mode (expected off|hud|full): " + *value);
            }
            options.uiMode = *uiMode;
        }
        else if (matchOption("--hud", value))
        {
            if (!value)
            {
                return makeError(ErrorCode::kInvalidArgument, "Missing value after --hud");
            }
            const auto level = parseHudLevel(*value);
            if (!level)
            {
                return makeError(ErrorCode::kInvalidArgument, "Unknown HUD level (expected off|fps|full|graph): " + *value);
            }
            options.hudLevel = *level;
        }
        else if (matchOption("--post", value))
        {
            if (!value)
            {
                return makeError(ErrorCode::kInvalidArgument, "Missing value after --post");
            }
            const auto post = parsePostMode(*value);
            if (!post)
            {
                return makeError(ErrorCode::kInvalidArgument, "Unknown post-processing mode (expected none|hdr|bloom|full): " + *value);
            }
            options.post = *post;
        }
        else if (matchOption("--theme", value))
        {
            if (!value)
            {
                return makeError(ErrorCode::kInvalidArgument, "Missing value after --theme");
            }
            const auto theme = matchToken(*value, kValidThemes);
            if (!theme)
            {
                return makeError(ErrorCode::kInvalidArgument, "Unknown theme (expected dark|light|framed|argile): " + *value);
            }
            options.theme = std::string(*theme);
        }
        else if (matchOption("--tab", value))
        {
            if (!value)
            {
                return makeError(ErrorCode::kInvalidArgument, "Missing value after --tab");
            }
            const auto tab = matchToken(*value, kValidTabs);
            if (!tab)
            {
                return makeError(ErrorCode::kInvalidArgument,
                                 "Unknown tab (expected scene|widgets|controls|color|windows|layout|themes): " + *value);
            }
            options.tab = std::string(*tab);
        }
        else if (matchOption("--debug-tab", value))
        {
            if (!value || (*value != "console" && *value != "widgets" && *value != "entities" && *value != "profiler"))
            {
                return makeError(ErrorCode::kInvalidArgument,
                                 "Unknown --debug-tab value (expected console|widgets|entities|profiler): " + value.value_or(std::string()));
            }
            options.debugTools = true;
            options.debugTab = std::move(*value);
        }
        else if (matchOption("--hover", value))
        {
            if (!value || value->empty())
            {
                return makeError(ErrorCode::kInvalidArgument, "Missing value after --hover");
            }
            options.hoverId = std::move(*value);
        }
        else if (matchOption("--focus", value))
        {
            if (!value || value->empty())
            {
                return makeError(ErrorCode::kInvalidArgument, "Missing value after --focus");
            }
            options.focusId = std::move(*value);
        }
        else if (matchOption("--click", value))
        {
            if (!value || value->empty())
            {
                return makeError(ErrorCode::kInvalidArgument, "Missing value after --click");
            }
            options.clickId = std::move(*value);
        }
        else if (matchOption("--size", value))
        {
            if (!value)
            {
                return makeError(ErrorCode::kInvalidArgument, "Missing value after --size");
            }
            const std::size_t sep = value->find_first_of("xX");
            const auto width = sep == std::string::npos ? std::nullopt : parseUnsigned(std::string_view(*value).substr(0, sep), kMaxDimension);
            const auto height = sep == std::string::npos ? std::nullopt : parseUnsigned(std::string_view(*value).substr(sep + 1), kMaxDimension);
            if (!width || !height || *width < kMinWidth || *height < kMinHeight)
            {
                return makeError(ErrorCode::kInvalidArgument, "Invalid value for --size (expected WxH, at least 640x400): " + *value);
            }
            options.width = static_cast<int>(*width);
            options.height = static_cast<int>(*height);
        }
        else if (matchOption("--capture", value))
        {
            if (!value || value->empty())
            {
                return makeError(ErrorCode::kInvalidArgument, "Missing value after --capture");
            }
            options.captureDirectory = std::move(*value);
        }
        else if (matchOption("--instances", value))
        {
            if (!value)
            {
                return makeError(ErrorCode::kInvalidArgument, "Missing value after --instances");
            }
            const auto count = parseUnsigned(*value, 1000000U);
            if (!count)
            {
                return makeError(ErrorCode::kInvalidArgument, "Invalid value for --instances (0 to 1000000): " + *value);
            }
            options.instances = *count;
        }
        else if (matchOption("--gpu-driven", value))
        {
            if (!value || (*value != "on" && *value != "off"))
            {
                return makeError(ErrorCode::kInvalidArgument, "Invalid value for --gpu-driven (expected on or off)");
            }
            options.gpuDriven = *value == "on";
        }
        else if (matchOption("--aa", value))
        {
            const auto mode = value ? orosmo::renderer::parseAntiAliasingMode(*value) : std::nullopt;
            if (!mode)
            {
                return makeError(ErrorCode::kInvalidArgument,
                                 "Invalid value for --aa (none|fxaa|smaa|taa): " + (value ? *value : std::string("<missing>")));
            }
            options.antiAliasing = *mode;
        }
        else if (matchOption("--taa-scene-depth", value))
        {
            if (!value || (*value != "on" && *value != "off"))
            {
                return makeError(ErrorCode::kInvalidArgument, "Invalid value for --taa-scene-depth (expected on or off)");
            }
            options.taaSceneDepth = *value == "on";
            sceneDepthGiven = true;
        }
        else if (matchOption("--taa-stable-clip", value))
        {
            if (!value || (*value != "on" && *value != "off"))
            {
                return makeError(ErrorCode::kInvalidArgument, "Invalid value for --taa-stable-clip (expected on or off)");
            }
            options.taaStableClip = *value == "on";
            stableClipGiven = true;
        }
        else if (matchOption("--smaa-on-output", value))
        {
            if (!value || (*value != "on" && *value != "off"))
            {
                return makeError(ErrorCode::kInvalidArgument, "Invalid value for --smaa-on-output (expected on or off)");
            }
            options.smaaOnOutput = *value == "on";
            onOutputGiven = true;
        }
        else if (matchOption("--upscale", value))
        {
            const auto choice = value ? parseUpscaleChoice(*value) : std::nullopt;
            if (!choice)
            {
                return makeError(ErrorCode::kInvalidArgument,
                                 "Invalid value for --upscale (bilinear|fsr1|taau): " + (value ? *value : std::string("<missing>")));
            }
            options.upscale = *choice;
        }
        else if (matchOption("--render-scale", value))
        {
            // core::parseFloat : indépendant de la locale, toute la chaîne lue (comme --cascade-blend).
            const std::optional<float> parsed = value ? orosmo::core::parseFloat(*value) : std::nullopt;
            const float scale = parsed.value_or(0.0f);
            if (!parsed || !std::isfinite(scale) || scale < 0.25f || scale > 1.0f)
            {
                return makeError(ErrorCode::kInvalidArgument,
                                 "Invalid value for --render-scale (0.25 to 1): " + (value ? *value : std::string("<missing>")));
            }
            options.renderScale = scale;
        }
        else if (matchOption("--dof", value)) // REN-20 : D,N[,F]
        {
            std::vector<float> numbers;
            for (std::string_view rest = value ? std::string_view(*value) : std::string_view(); value;)
            {
                const std::size_t comma = rest.find(',');
                const std::optional<float> number = orosmo::core::parseFloat(rest.substr(0, comma));
                if (!number)
                {
                    numbers.clear();
                    break;
                }
                numbers.push_back(*number);
                if (comma == std::string_view::npos)
                {
                    break;
                }
                rest.remove_prefix(comma + 1);
            }
            if (numbers.size() < 2 || numbers.size() > 3)
            {
                return makeError(ErrorCode::kInvalidArgument, "Invalid value for --dof (distance,aperture[,focal length], e.g. 6,2.8 or 6,2.8,50): " +
                                                                  (value ? *value : std::string("<missing>")));
            }
            auto dof = orosmo::app::depthOfFieldSettings(numbers[0], numbers[1], numbers.size() == 3 ? numbers[2] : 0.0f);
            if (!dof)
            {
                return makeError(ErrorCode::kInvalidArgument, "Invalid value for --dof (" + dof.error().message + "): " + *value);
            }
            options.depthOfField = *dof;
        }
        else if (matchOption("--motion-blur", value)) // REN-20
        {
            const std::optional<float> parsed = value ? orosmo::core::parseFloat(*value) : std::nullopt;
            if (!parsed || !orosmo::app::motionBlurSettings(*parsed))
            {
                return makeError(ErrorCode::kInvalidArgument, "Invalid value for --motion-blur (0 to 1): " + (value ? *value : std::string("<missing>")));
            }
            options.motionBlur = *parsed;
        }
        else if (matchOption("--dynamic-resolution", value)) // REN-20
        {
            const std::optional<float> parsed = value ? orosmo::core::parseFloat(*value) : std::nullopt;
            if (!parsed || !orosmo::app::dynamicResolutionSettings(*parsed))
            {
                return makeError(ErrorCode::kInvalidArgument,
                                 "Invalid value for --dynamic-resolution (milliseconds, more than 0 and at most 1000): " + (value ? *value : std::string("<missing>")));
            }
            options.dynamicResolution = *parsed;
        }
        else if (matchOption("--debug-view", value))
        {
            const auto view = value ? orosmo::renderer::debugViewFromName(*value) : std::nullopt;
            if (!view)
            {
                return makeError(ErrorCode::kInvalidArgument,
                                 "Invalid value for --debug-view (none|normals|albedo|overdraw|lod|wireframe|motion|uv2|cascades|clusters): " + (value ? *value : std::string("<missing>")));
            }
            options.debugView = *view;
        }
        else if (argument == "--freeze-frustum")
        {
            options.freezeFrustum = true;
        }
        else if (matchOption("--shadows", value))
        {
            if (!value || (*value != "on" && *value != "off"))
            {
                return makeError(ErrorCode::kInvalidArgument, "Invalid value for --shadows (expected on or off)");
            }
            options.shadows = *value == "on";
            options.shadowsGiven = true;
        }
        else if (matchOption("--shadow-quality", value))
        {
            const auto quality = value ? parseShadowQuality(*value) : std::nullopt;
            if (!quality)
            {
                return makeError(ErrorCode::kInvalidArgument, "Invalid value for --shadow-quality (low, medium or high): " + value.value_or(""));
            }
            options.shadowQuality = *quality;
        }
        else if (matchOption("--soft-shadows", value))
        {
            if (!value || (!equalsIgnoreCase(*value, "on") && !equalsIgnoreCase(*value, "off")))
            {
                return makeError(ErrorCode::kInvalidArgument, "Invalid value for --soft-shadows (expected on or off)");
            }
            options.softShadows = equalsIgnoreCase(*value, "on");
            options.softShadowsGiven = true;
        }
        else if (const auto effect = lightingEffectOption(argument); effect.member != nullptr && matchOption(effect.flag, value))
        {
            // M10 L9 : un effet de --scene lighting, on|off (casse indifférente, comme --soft-shadows).
            if (!value || (!equalsIgnoreCase(*value, "on") && !equalsIgnoreCase(*value, "off")))
            {
                return makeError(ErrorCode::kInvalidArgument, "Invalid value for " + std::string(effect.flag) + " (expected on or off)");
            }
            options.lightingEffects.*effect.member = equalsIgnoreCase(*value, "on");
            lightingOptionGiven = effect.flag;
        }
        else if (argument == "--bake-lighting")
        {
            options.bakeLighting = true;
            lightingOptionGiven = "--bake-lighting";
        }
        else if (matchOption("--contact-shadows", value))
        {
            if (!value || (!equalsIgnoreCase(*value, "on") && !equalsIgnoreCase(*value, "off")))
            {
                return makeError(ErrorCode::kInvalidArgument, "Invalid value for --contact-shadows (expected on or off)");
            }
            options.contactShadows = equalsIgnoreCase(*value, "on");
        }
        else if (matchOption("--cascade-blend", value))
        {
            const std::optional<float> blend = value ? orosmo::core::parseFloat(*value) : std::nullopt;
            if (!blend || !(*blend >= 0.0f && *blend <= 0.5f))
            {
                return makeError(ErrorCode::kInvalidArgument, "Invalid value for --cascade-blend (expected a number from 0 to 0.5)");
            }
            options.cascadeBlend = *blend;
        }
        else if (matchOption("--lightmapper", value)) // M10 bis L14
        {
            if (value && equalsIgnoreCase(*value, "cpu"))
                options.lightmapper = orosmo::renderer::Lightmapper::kCpu;
            else if (value && equalsIgnoreCase(*value, "gpu"))
                options.lightmapper = orosmo::renderer::Lightmapper::kGpu;
            else if (value && equalsIgnoreCase(*value, "auto"))
                options.lightmapper = orosmo::renderer::Lightmapper::kAuto;
            else
                return makeError(ErrorCode::kInvalidArgument, "Invalid value for --lightmapper (expected cpu, gpu or auto)");
            lightingOptionGiven = "--lightmapper";
        }
        else if (matchOption("--transparent-shadow", value))
        {
            const auto mode = value ? orosmo::renderer::transparentShadowModeFromName(*value) : std::unexpected(makeError(ErrorCode::kInvalidArgument, "").error());
            if (!mode)
            {
                return makeError(ErrorCode::kInvalidArgument, "Invalid value for --transparent-shadow (none, full, masked or dithered)");
            }
            options.transparentShadow = *mode;
        }
        else if (matchOption("--lighting", value))
        {
            const auto mode = value ? parseLightingMode(*value) : std::nullopt;
            if (!mode)
            {
                return makeError(ErrorCode::kInvalidArgument, "Invalid value for --lighting (forward or forwardplus): " + value.value_or(""));
            }
            options.lighting = *mode;
        }
        else if (matchOption("--lights", value))
        {
            const auto count = value ? parseUnsigned(*value, 100000U) : std::nullopt;
            if (!count)
            {
                return makeError(ErrorCode::kInvalidArgument, "Invalid value for --lights (0 to 100000): " + value.value_or(""));
            }
            options.pointLights = *count;
        }
        else if (matchOption("--sim-agents", value))
        {
            const auto count = value ? parseUnsigned(*value, 1000000U) : std::nullopt;
            if (!count || *count == 0)
            {
                return makeError(ErrorCode::kInvalidArgument, "Invalid value for --sim-agents (1 to 1000000): " + value.value_or(""));
            }
            options.simAgents = *count;
        }
        else if (matchOption("--seed", value))
        {
            const auto seed = value ? parseUnsigned64(*value, std::numeric_limits<std::uint64_t>::max()) : std::nullopt;
            if (!seed)
            {
                return makeError(ErrorCode::kInvalidArgument, "Invalid value for --seed (unsigned 64-bit integer): " + value.value_or(""));
            }
            options.simSeed = *seed;
            simSeedGiven = true;
        }
        else if (matchOption("--sim-steps", value))
        {
            const auto steps = value ? parseUnsigned64(*value, 10000000U) : std::nullopt;
            if (!steps)
            {
                return makeError(ErrorCode::kInvalidArgument, "Invalid value for --sim-steps (0 to 10000000): " + value.value_or(""));
            }
            options.simSteps = *steps;
            simStepsGiven = true;
        }
        else if (matchOption("--scene", value))
        {
            if (!value || (*value != "default" && *value != "mixed" && *value != "anim" && *value != "valley" && *value != "valley-dusk" &&
                           *value != "lighting"))
            {
                return makeError(ErrorCode::kInvalidArgument,
                                 "Invalid value for --scene (default, mixed, anim, valley, valley-dusk or lighting): " + (value ? *value : std::string()));
            }
            options.lightingScene = *value == "lighting";
            options.mixedScene = *value == "mixed";
            options.animScene = *value == "anim";
            options.landscape = *value == "valley" ? SceneLandscape::kValley : *value == "valley-dusk" ? SceneLandscape::kValleyDusk : SceneLandscape::kNone;
        }
        else if (matchOption("--perf-report", value)) // M10 bis L15
        {
            if (!value || value->empty())
            {
                return makeError(ErrorCode::kInvalidArgument, "Missing file after --perf-report");
            }
            options.perfReport = *value;
        }
        else if (matchOption("--perf-frames", value))
        {
            if (!value)
            {
                return makeError(ErrorCode::kInvalidArgument, "Missing value after --perf-frames");
            }
            const auto frames = parseUnsigned(*value, 100000U);
            if (!frames || *frames < kMinPerfFrames)
            {
                return makeError(ErrorCode::kInvalidArgument,
                                 "Invalid frame count for --perf-frames (" + std::to_string(kMinPerfFrames) + " to 100000): " + *value);
            }
            options.perfFrames = *frames;
            perfFramesGiven = true;
        }
        else if (matchOption("--capture-frames", value))
        {
            if (!value)
            {
                return makeError(ErrorCode::kInvalidArgument, "Missing value after --capture-frames");
            }
            const auto frames = parseUnsigned(*value, 100000U);
            if (!frames || *frames == 0)
            {
                return makeError(ErrorCode::kInvalidArgument, "Invalid frame count for --capture-frames: " + *value);
            }
            options.captureFrames = *frames;
        }
        else
        {
            return makeError(ErrorCode::kInvalidArgument, "Unknown argument: " + argument);
        }
    }

    if (!lightingOptionGiven.empty() && !options.lightingScene)
    {
        return makeError(ErrorCode::kInvalidArgument, std::string(lightingOptionGiven) + " requires --scene lighting");
    }
    if (options.lightingScene)
    {
        // La scène de l'éclairage ne lit pas les options de la cour : les refuser plutôt que de rendre une image qui ne les suit pas.
        const std::pair<bool, const char *> courtyardOnly[] = {
            {options.instances > 0, "--instances"},
            {options.gpuDriven, "--gpu-driven"},
            {options.pointLights > 0, "--lights"},
            {options.post != PostMode::kNone, "--post"},
            {options.antiAliasing != orosmo::renderer::AntiAliasingMode::kNone, "--aa"},
            {options.debugView != orosmo::renderer::DebugView::kNone, "--debug-view"},
            {options.transparentShadow.has_value(), "--transparent-shadow"},
            {options.freezeFrustum, "--freeze-frustum"},
            {options.lighting != LightingMode::kForward, "--lighting"},
            {options.shadowsGiven && !options.shadows, "--shadows off"}, // la scène a toujours ses ombres
            {options.contactShadows, "--contact-shadows"},
            {options.cascadeBlend > 0.0f, "--cascade-blend"},
            {options.upscale != UpscaleChoice::kBilinear, "--upscale"},
            {options.renderScale.has_value(), "--render-scale"},
            {options.depthOfField.has_value(), "--dof"},
            {options.motionBlur.has_value(), "--motion-blur"},
            {options.fpsLimit > 0, "--fps-limit"}, // l'API simple n'a pas de limite de cadence : vsync on ou off seulement (G1125)
            {!options.hoverId.empty() || !options.clickId.empty() || !options.focusId.empty(), "--hover, --click and --focus"},
        };
        for (const auto &[given, flag] : courtyardOnly)
        {
            if (given)
            {
                return makeError(ErrorCode::kInvalidArgument, std::string(flag) + " is not read by --scene lighting");
            }
        }
        if (options.bakeLighting && !options.captureDirectory.empty())
        {
            return makeError(ErrorCode::kInvalidArgument, "--bake-lighting bakes then quits: it cannot be combined with --capture");
        }
        if (options.lightmapper && !options.bakeLighting)
        {
            return makeError(ErrorCode::kInvalidArgument, "--lightmapper chooses the lightmap baker: it requires --bake-lighting");
        }
        if (options.bakeLighting && options.lightingEffects.bakedLighting)
        {
            return makeError(ErrorCode::kInvalidArgument,
                             "--bake-lighting writes the baked file that --baked-lighting on reads: run them in two commands");
        }
    }

    // M10 bis L15 : --perf-report fixe lui-même le nombre d'images.
    if (perfFramesGiven && options.perfReport.empty())
    {
        return makeError(ErrorCode::kInvalidArgument, "--perf-frames requires --perf-report");
    }
    if (!options.perfReport.empty())
    {
        if (!options.captureDirectory.empty())
        {
            return makeError(ErrorCode::kInvalidArgument, "--perf-report renders --perf-frames frames then quits: it cannot be combined with --capture");
        }
        if (options.bakeLighting)
        {
            return makeError(ErrorCode::kInvalidArgument, "--perf-report measures frames: it cannot be combined with --bake-lighting");
        }
        if (options.simAgents > 0)
        {
            return makeError(ErrorCode::kInvalidArgument, "--perf-report measures the rendering: it cannot be combined with --sim-agents");
        }
        if (!options.gpuTimingsGiven)
        {
            options.gpuTimings = GpuTimingsMode::kOn; // temps GPU des passes dans le rapport
        }
    }

    if (options.simAgents == 0 && (simSeedGiven || simStepsGiven))
    {
        return makeError(ErrorCode::kInvalidArgument, "--seed and --sim-steps require --sim-agents");
    }
    if (options.simAgents > 0 && (options.headless || !options.captureDirectory.empty()))
    {
        return makeError(ErrorCode::kInvalidArgument, "--sim-agents runs without window nor graphics device: it cannot be combined with --headless or --capture");
    }

    if (sceneDepthGiven &&
        (options.antiAliasing != orosmo::renderer::AntiAliasingMode::kTaa || options.upscale == UpscaleChoice::kTaau))
    {
        return makeError(ErrorCode::kInvalidArgument, "--taa-scene-depth requires --aa taa, without --upscale taau (which replaces it)");
    }
    if (stableClipGiven && options.antiAliasing != orosmo::renderer::AntiAliasingMode::kTaa && options.upscale != UpscaleChoice::kTaau)
    {
        return makeError(ErrorCode::kInvalidArgument, "--taa-stable-clip requires --aa taa or --upscale taau");
    }

    if (onOutputGiven &&
        (options.antiAliasing != orosmo::renderer::AntiAliasingMode::kSmaa || options.upscale == UpscaleChoice::kTaau))
    {
        return makeError(ErrorCode::kInvalidArgument, "--smaa-on-output requires --aa smaa, without --upscale taau (which replaces it)");
    }

    if (!options.clickId.empty() && options.captureFrames < 3)
    {
        return makeError(ErrorCode::kInvalidArgument, "--click requires --capture-frames 3 or more");
    }

    if (!options.focusId.empty() && options.captureFrames < 2)
    {
        return makeError(ErrorCode::kInvalidArgument, "--focus requires --capture-frames 2 or more");
    }
    if (!options.focusId.empty() && options.uiMode != UiMode::kFull)
    {
        // La cible n'est cherchée que dans l'interface complète : une capture ne doit pas réussir sans appliquer le focus.
        return makeError(ErrorCode::kInvalidArgument, "--focus requires --ui full");
    }

    if (!options.hoverId.empty() && options.captureFrames < 2)
    {
        return makeError(ErrorCode::kInvalidArgument, "--hover requires --capture-frames 2 or more");
    }

    if (options.fpsLimit > 0 && options.vsyncExplicit && options.vsync)
    {
        return makeError(ErrorCode::kInvalidArgument, "--fps-limit turns the vertical synchronization off: it cannot be combined with --vsync on");
    }
    if (options.fpsLimit > 0)
    {
        options.vsync = false;
    }

    return options;
}

LightingEffects lightingEffectsFor(const LaunchOptions &options) noexcept
{
    LightingEffects effects = options.lightingEffects;
    effects.softShadows = options.softShadowsGiven ? options.softShadows : true;
    return effects;
}

std::string describeLightingEffects(const LightingEffects &effects)
{
    const std::pair<const char *, bool> states[] = {
        {"point-shadows", effects.pointShadows},         {"area-lights", effects.areaLights}, {"ssr", effects.reflections},
        {"soft-shadows", effects.softShadows},           {"emissive-lighting", effects.emissiveLighting},
        {"gi", effects.globalIllumination},              {"baked-lighting", effects.bakedLighting},
        {"dedicated-shadows", effects.dedicatedShadows}, {"gi-volumes", effects.giVolumes}, {"gi-cascades", effects.giCascades},
        {"half-gi", effects.halfGi},                     {"half-shadows", effects.halfShadows},
        {"half-area-lights", effects.halfAreaLights},    {"half-exact-edges", effects.halfExactEdges},
        {"area-shadows", effects.areaShadows},           {"glass", effects.glass},
    };
    std::string text;
    for (const auto &[name, on] : states)
    {
        text += (text.empty() ? "" : ", ");
        text += name;
        text += on ? " on" : " off";
    }
    return text;
}

void printUsage(std::ostream &out)
{
    out << "Usage: Orosmo [--api|--backend <name>] [--strict-backend] [--choose-api] [--list-apis] [--ui off|hud|full] [--hud off|fps|full|graph]\n"
        << "              [--theme dark|light|framed|argile]"
        << " [--tab scene|widgets|controls|color|windows|layout|themes] [--size WxH]\n"
        << "              [--instances N] [--gpu-driven off|on] [--debug-view none|normals|albedo|overdraw|lod|wireframe|motion|uv2|cascades|clusters] [--freeze-frustum]\n"
        << "              [--shadows off|on] [--shadow-quality low|medium|high] [--soft-shadows off|on] [--contact-shadows off|on] [--cascade-blend F] [--transparent-shadow none|full|masked|dithered] [--scene default|mixed|anim|valley|valley-dusk|lighting] [--lighting forward|forwardplus] [--lights N] [--post none|hdr|bloom|full]\n"
        << "              [--aa none|fxaa|smaa|taa] [--taa-scene-depth on|off] [--taa-stable-clip on|off] [--smaa-on-output on|off] [--upscale bilinear|fsr1|taau] [--render-scale S] [--dynamic-resolution MS]\n"
        << "              [--dof D,N[,F]] [--motion-blur S]\n"
        << "              [--point-shadows|--area-lights|--ssr|--emissive-lighting|--gi|--baked-lighting|--dedicated-shadows|--gi-volumes|--gi-cascades|--half-gi|--half-shadows|--half-area-lights|--half-exact-edges|--area-shadows|--glass on|off] [--bake-lighting [--lightmapper cpu|gpu|auto]]\n"
        << "              [--headless] [--vsync [on|off]] [--fps-limit N] [--direct-present on|off] [--gpu-timings auto|on|off]\n"
        << "              [--perf-report <file> [--perf-frames N]]\n"
        << "              [--frames-in-flight 1|2|3] [--graph-cache on|off]\n"
        << "              [--capture <dir> [--capture-frames N] [--hover <id>] [--click <id>] [--focus <id>]]\n"
        << "              [--debug-tools] [--debug-tab console|widgets|entities|profiler]\n"
        << "              [--sim-agents N [--seed S] [--sim-steps K]] [--help]\n";
    out << "Available API names: " << joinBackendNames() << '\n';
    out << "Backend : Vulkan by default; --backend is an alias of --api. If Vulkan cannot start (no loader, no Vulkan 1.3 GPU), the reason is printed\n";
    out << "          and OpenGL is used instead; --strict-backend disables this fallback and exits with an error.\n";
    out << "Example: Orosmo --api opengl --ui full --theme dark --tab scene\n";
    out << "Capture : renders N frames (default 10) at WxH (default 1280x720, min 640x400), writes <dir>/scene.png and\n";
    out << "          <dir>/ui.png, then exits. --hover/--click simulate pointer interaction (--click needs >= 3 frames, --hover >= 2);\n"
        << "          --focus gives the keyboard focus to a widget, focus ring shown (>= 2 frames).\n";
    out << "Headless: --headless creates no window (offscreen device, fixed time step), renders N frames and exits;\n";
    out << "          combine it with --capture <dir> to save the images.\n";
    out << "Pacing  : vertical synchronization is on by default; --vsync off removes it (no limit), --fps-limit N (10 to 1000) caps\n";
    out << "          the frame rate at N FPS instead (vsync off). No effect with --headless. The Esc UI changes the mode live.\n";
    out << "Present : --direct-present off makes Vulkan render into an offscreen image copied to the window at present (on by\n";
    out << "          default: drawn straight into the window image, one copy less). On may flicker at very high frame rates\n";
    out << "          without vsync on some compositors (UI missing, black areas). No effect with OpenGL or --headless.\n";
    out << "GPU timers: --gpu-timings auto (default) only measures GPU times while the HUD shows them (levels full and graph);\n";
    out << "          on / off force them (tools that read the 'Perf: RenderGraph/...' lines use on).\n";
    out << "Perf    : --perf-report <file> renders --perf-frames N frames (default 600; the first quarter is not measured), writes a\n";
    out << "          JSON report (CPU and GPU time of each pass, median and 95th percentile, frame time, draw calls, memory by\n";
    out << "          category, resolution, API and driver), then quits. Turns the GPU timers on (unless --gpu-timings off). Not with\n";
    out << "          --capture or --bake-lighting. Use --vsync off (or --headless) to measure more than the display rate.\n";
    out << "Frames  : --frames-in-flight 1|2|3 (default 2) sets how many frames the CPU may prepare ahead of the GPU; --graph-cache\n";
    out << "          on (default) keeps the render graph between frames while plugins, targets and sizes stay the same, off rebuilds it.\n";
    out << "HUD     : --hud sets the performance panel shown with --ui hud: off (nothing), fps (FPS only), full (default: every\n";
    out << "          measurement), graph (full + CPU/GPU frame time history in the bottom right corner). Ctrl+F cycles the levels.\n";
    out << "Tools   : F12 (or --debug-tools) opens the engine debug tools: console (log, commands: help, hud, camera),\n";
    out << "          widget inspector (tree, computed sizes, hover highlight), entity inspector, profiler. --debug-tab picks the tab.\n";
    out << "          Debug builds: F11 toggles borderless, F10 fullscreen.\n";
    out << "Debug   : --debug-view shows normals, albedo, overdraw, LOD colors (needs --instances), wireframe, motion vectors, lightmap UVs (uv2),\n";
    out << "          the shadow cascade that shades each pixel (cascades, needs --shadows on) or the lights per cluster as a heatmap\n";
    out << "          (clusters, needs --lighting forwardplus);\n";
    out << "          --freeze-frustum freezes the culling frustum of the instanced objects (needs --instances) and draws it.\n";
    out << "Instances: --instances N adds N instanced objects around the courtyard (frustum culling, distance LOD); the draw\n";
    out << "          calls and culling statistics are logged.\n";
    out << "GPU-driven: --gpu-driven on culls those objects on the GPU (persistent GPU scene, multi-draw indirect, Hi-Z occlusion\n";
    out << "          from the previous frame); GPU and CPU culling counts are logged side by side. Falls back to CPU culling.\n";
    out << "Shadows  : --shadows on draws cascaded sun shadows with a cache (redrawn only where something moves); the shadow\n";
    out << "          update statistics are logged. Off by default.\n";
    out << "          --shadow-quality low|medium|high picks the shadow preset (cascade and spot resolution, cascade count, atlas size,\n";
    out << "          PCF radius, distance, update rate); high (default) is the engine defaults. Needs --shadows on.\n";
    out << "          --soft-shadows on widens the edge of the shadows with the distance to what casts them (PCSS). Off by default.\n";
    out << "          --contact-shadows on adds short screen-space contact shadows of the sun (the scene depth becomes a texture).\n";
    out << "          --cascade-blend F (0 to 0.5) blends each cascade into the next over that fraction of its half size. 0 by default.\n";
    out << "          --transparent-shadow none|full|masked|dithered makes the panes of --scene mixed cast a shadow of that kind\n";
    out << "          (needs --shadows on; absent: the panes cast no shadow).\n";
    out << "Post:     --post hdr renders the scene in HDR with ACES tonemapping; bloom adds bloom; full adds auto exposure,\n";
    out << "          a color grading LUT and a vignette. none (default) keeps the LDR scene unchanged.\n";
    out << "AA:       --aa fxaa|smaa run on the displayed values (after tonemapping); taa jitters the camera and accumulates\n";
    out << "          the HDR scene before the post-processing (motion vectors, history rejection). none (default): no AA.\n";
    out << "          --taa-scene-depth off: the TAA reads its own depth target instead of the scene depth (dearer; does not see a crowd).\n";
    out << "          --taa-stable-clip off: with --aa taa or --upscale taau, the former history clamp, upset by rounding (dearer, less smooth edges).\n";
    out << "          --smaa-on-output off: SMAA rewrites the whole image instead of correcting the finished one in place (dearer).\n";
    out << "Upscale : --render-scale S (0.25 to 1) renders the scene at S times the output size; --upscale picks how it is brought\n";
    out << "          back: bilinear (default), fsr1 (AMD FSR1: edge-adaptive upsampling + sharpening) or taau (temporal upsampling:\n";
    out << "          jittered samples accumulated in an output-size history; replaces --aa, also anti-aliases at scale 1).\n";
    out << "          --dynamic-resolution MS lets the render scale follow the GPU time of a frame (0.5 to 1) to stay within MS\n";
    out << "          milliseconds (GPU timers; the CPU frame time without them); it then drives the render scale of the menu.\n";
    out << "Camera  : --dof D,N[,F] adds a depth of field: sharp at D metres, blurred nearer and farther, more with a small\n";
    out << "          aperture N (f-stop, 0.7 to 32) and a long focal length F (mm, 1 to 1000; absent: from the field of view).\n";
    out << "          --motion-blur S (0 to 1) blurs what moves on the screen along its motion; S is the part of a frame the\n";
    out << "          shutter stays open (0.5: 180 degrees). Both off by default (reference captures unchanged).\n";
    out << "Anim    : --scene anim adds a skinned, animated model generated by code (written to glTF, then imported), driven by a\n";
    out << "          state machine and skinned by a compute pass, and a crowd of 1000 agents (one draw call per skinned primitive).\n";
    out << "          Its color texture (path logged) is reloaded live when the file changes on disk.\n";
    out << "Valley  : --scene valley draws a low poly landscape generated by code (seed 7) instead of the courtyard: a valley, its\n";
    out << "          river, a village, fields, autumn trees, rocks and far ridges, under a low sun (long shadows with --shadows on);\n";
    out << "          --scene valley-dusk is the same valley at dusk, lit windows and lanterns (bloom with --post bloom|full).\n";
    out << "M10     : --scene lighting shows the advanced lighting (simple API scene): area lights, a shadowed point light, a wide\n";
    out << "          sun (soft shadows), a glowing cube that lights, light probes and a reflection probe, screen-space reflections, a\n";
    out << "          stool with dedicated shadows, a glass ball that refracts what is behind it. Each effect is on; --point-shadows,\n";
    out << "          --area-lights (point lights instead), --ssr, --soft-shadows, --emissive-lighting, --gi, --dedicated-shadows off\n";
    out << "          turn one off (same camera: compare captures); --glass off removes the glass ball and its stand.\n";
    out << "          --half-gi off computes the global illumination for every pixel instead of one out of four (enlarged);\n";
    out << "          --half-shadows off does the same for the shadows; --half-exact-edges off is faster (small steps on thin shadows).\n";
    out << "          --half-area-lights off does the same for the area lights without a shadow;\n";
    out << "          --area-shadows on gives a shadow to the disk light above the stool (off by default).\n";
    out << "          --gi-volumes on adds a finer volume of probes over the glowing cube and the sphere (the finest volume wins,\n";
    out << "          blended over half a cell); --gi-cascades on adds probes that follow the camera (both off by default).\n";
    out << "          --bake-lighting bakes the scene (probes, lightmaps) to bin/<build>/baked/m10-lighting.oglight and quits;\n";
    out << "          --baked-lighting on then reads it. --lightmapper cpu|gpu|auto chooses the lightmap baker (requires --scene\n";
    out << "          lighting and --bake-lighting): cpu (default) gives the same bytes on every platform; gpu bakes in a compute\n";
    out << "          shader, close to the CPU result but not the same bytes (same bytes again on the same machine), and falls back\n";
    out << "          to the CPU without compute; auto takes the GPU when it can. --gpu-timings on prints the GPU time of each pass,\n";
    out << "          median and 10th percentile (Perf: pass ...).\n";
    out << "          In a window, keys 1 to 7 toggle the effects, 8 the dynamic resolution (on at start, except with --perf-report or --gpu-timings on); Escape quits. At --capture-frames 120 the light probes are still\n";
    out << "          converging (about 430 frames after the start of this scene; with --gpu-timings on, Perf: gi updating=0 when done). --fps-limit N\n";
    out << "          (N > 0) is refused (vsync on|off only); --fps-limit 0 is accepted.\n";
    out << "Lighting: --lighting forwardplus uses clustered forward+ lighting (depth pre-pass, clusters filled by a compute pass;\n";
    out << "          falls back to forward without compute shaders). --lights N adds N deterministic point lights.\n";
    out << "Simulation: --sim-agents N runs N agents on the fixed-step simulation without window nor graphics device (seed\n";
    out << "          --seed S, default 42; --sim-steps K steps, default 1000), prints the state fingerprint and exits.\n";
}

bool promptForBackend(std::istream &input, std::ostream &output, Backend &selected)
{
    output << "Select a graphics API:\n";
    for (std::size_t index = 0; index < kAllBackends.size(); ++index)
    {
        output << "  " << (index + 1) << ". " << backendDisplayName(kAllBackends[index]) << " - " << backendAvailabilityMessage(kAllBackends[index]) << '\n';
    }
    output << "Press Enter for " << backendDisplayName(Backend::kVulkan) << ".\n";
    output << "> ";

    std::string choice;
    if (!std::getline(input, choice))
    {
        return false;
    }
    if (choice.empty())
    {
        selected = Backend::kVulkan;
        return true;
    }
    for (std::size_t index = 0; index < kAllBackends.size(); ++index)
    {
        if (choice == std::to_string(index + 1))
        {
            selected = kAllBackends[index];
            return true;
        }
    }
    return false;
}

BackendAvailability backendAvailability(Backend api) noexcept
{
    if (orosmo::rhi::isBackendCompiled(api))
    {
        return BackendAvailability::kAvailable;
    }
#ifndef __APPLE__
    if (api == Backend::kMetal)
    {
        return BackendAvailability::kUnsupportedPlatform;
    }
#endif
    return BackendAvailability::kNotBuilt; // Metal : M9
}

bool isBackendAvailable(Backend api) noexcept { return backendAvailability(api) == BackendAvailability::kAvailable; }

std::string backendAvailabilityMessage(Backend api)
{
    const std::string name(backendDisplayName(api));
    switch (backendAvailability(api))
    {
        case BackendAvailability::kAvailable: return name + " backend is available.";
        case BackendAvailability::kNotBuilt:
            return name + " backend selection is recognized, but this backend is not available yet (Metal: M9).";
        case BackendAvailability::kUnsupportedPlatform: return name + " backend is not supported on this platform.";
    }
    return "Unknown graphics backend state.";
}

BackendDecision resolveBackend(Backend requested, bool strict, BackendAvailability availability, std::string_view failureReason)
{
    BackendDecision decision;
    decision.backend = requested;
    const bool failed = availability != BackendAvailability::kAvailable || !failureReason.empty();
    if (!failed)
    {
        return decision;
    }
    std::string reason = failureReason.empty() ? backendAvailabilityMessage(requested) : std::string(failureReason);
    if (requested != Backend::kVulkan)
    {
        // Pas de repli pour OpenGL (le repli lui-même) ni pour Metal (macOS seulement, M9).
        decision.refused = true;
        decision.message = failureReason.empty() ? std::move(reason) : std::string(backendDisplayName(requested)) + " cannot start: " + reason;
        return decision;
    }
    if (strict)
    {
        decision.refused = true;
        decision.message = "Vulkan cannot start and --strict-backend forbids the OpenGL fallback: " + reason;
        return decision;
    }
    decision.backend = Backend::kOpenGL;
    decision.fellBack = true;
    decision.message = "Vulkan cannot start (" + reason + "); falling back to OpenGL.";
    return decision;
}

std::optional<UpscaleChoice> parseUpscaleChoice(std::string_view value) noexcept
{
    constexpr std::pair<const char *, UpscaleChoice> kChoices[] = {
        {"bilinear", UpscaleChoice::kBilinear}, {"fsr1", UpscaleChoice::kFsr1}, {"taau", UpscaleChoice::kTaau}};
    for (const auto &[name, choice] : kChoices)
    {
        if (equalsIgnoreCase(value, name))
        {
            return choice;
        }
    }
    return std::nullopt;
}

std::string_view upscaleChoiceName(UpscaleChoice choice) noexcept
{
    switch (choice)
    {
    case UpscaleChoice::kBilinear:
        return "bilinear";
    case UpscaleChoice::kFsr1:
        return "fsr1";
    case UpscaleChoice::kTaau:
        break;
    }
    return "taau";
}

UpscaleDecision resolveUpscale(UpscaleChoice requested, orosmo::renderer::AntiAliasingMode antiAliasing, std::uint32_t instances)
{
    if (requested != UpscaleChoice::kTaau)
    {
        return {requested, antiAliasing, {}};
    }
    // M10 bis L10 (G169) : les objets instanciés écrivent l'AOV de mouvement : le TAAU les accepte, comme le TAA.
    (void)instances;
    if (antiAliasing != orosmo::renderer::AntiAliasingMode::kNone)
    {
        return {UpscaleChoice::kTaau, orosmo::renderer::AntiAliasingMode::kNone,
                std::string("--upscale taau replaces the anti-aliasing: --aa ") + orosmo::renderer::toString(antiAliasing) + " ignored"};
    }
    return {UpscaleChoice::kTaau, antiAliasing, {}};
}

AntiAliasingDecision resolveAntiAliasing(orosmo::renderer::AntiAliasingMode requested, std::uint32_t instances)
{
    // M10 bis L10 (G169) : les objets instanciés écrivent l'AOV de mouvement (culling CPU et GPU) : le TAA est accepté avec eux.
    (void)instances;
    return {requested, {}};
}

// M10 bis L15 : scène et réglages écrits dans le rapport de --perf-report.
std::string perfSceneName(const LaunchOptions &options)
{
    if (options.lightingScene)
    {
        return "lighting";
    }
    if (options.landscape == SceneLandscape::kValley)
    {
        return "valley";
    }
    if (options.landscape == SceneLandscape::kValleyDusk)
    {
        return "valley-dusk";
    }
    if (options.animScene)
    {
        return "anim";
    }
    return options.mixedScene ? "mixed" : "default";
}

std::vector<std::pair<std::string, std::string>> perfReportOptions(const LaunchOptions &options)
{
    const auto onOff = [](bool on) { return std::string(on ? "on" : "off"); };
    std::vector<std::pair<std::string, std::string>> out;
    // `framesInFlight` n'est pas ici : PerfRecorder::report écrit celui du périphérique (la scène lighting ne lit pas
    // --frames-in-flight ; revue de la PR #153).
    out.emplace_back("gpuTimings", std::string(gpuTimingsModeName(options.gpuTimings)));
    if (options.lightingScene)
    {
        out.emplace_back("effects", describeLightingEffects(lightingEffectsFor(options)));
        out.emplace_back("shadowQuality", options.shadowQuality == ShadowQuality::kLow      ? "low"
                                          : options.shadowQuality == ShadowQuality::kMedium ? "medium"
                                                                                             : "high");
        return out;
    }
    out.emplace_back("ui", options.uiMode == UiMode::kOff ? "off" : options.uiMode == UiMode::kHud ? "hud" : "full");
    out.emplace_back("shadows", onOff(options.shadows));
    out.emplace_back("shadowQuality", options.shadowQuality == ShadowQuality::kLow      ? "low"
                                      : options.shadowQuality == ShadowQuality::kMedium ? "medium"
                                                                                         : "high");
    out.emplace_back("softShadows", onOff(options.softShadows));
    out.emplace_back("contactShadows", onOff(options.contactShadows));
    out.emplace_back("post", options.post == PostMode::kNone    ? "none"
                             : options.post == PostMode::kHdr   ? "hdr"
                             : options.post == PostMode::kBloom ? "bloom"
                                                                : "full");
    out.emplace_back("aa", orosmo::renderer::toString(options.antiAliasing));
    out.emplace_back("taaSceneDepth", onOff(options.taaSceneDepth));
    out.emplace_back("taaStableClip", onOff(options.taaStableClip));
    out.emplace_back("smaaOnOutput", onOff(options.smaaOnOutput));
    out.emplace_back("upscale", std::string(upscaleChoiceName(options.upscale)));
    out.emplace_back("renderScale", options.renderScale ? std::to_string(*options.renderScale) : std::string("1"));
    out.emplace_back("dynamicResolution", options.dynamicResolution ? std::to_string(*options.dynamicResolution) : std::string("off"));
    out.emplace_back("dof", options.depthOfField ? std::to_string(options.depthOfField->focusDistance) + "," + std::to_string(options.depthOfField->aperture) +
                                                       "," + std::to_string(options.depthOfField->focalLength)
                                                 : std::string("off"));
    out.emplace_back("motionBlur", options.motionBlur ? std::to_string(*options.motionBlur) : std::string("off"));
    out.emplace_back("lighting", options.lighting == LightingMode::kForwardPlus ? "forwardplus" : "forward");
    out.emplace_back("lights", std::to_string(options.pointLights));
    out.emplace_back("instances", std::to_string(options.instances));
    out.emplace_back("gpuDriven", onOff(options.gpuDriven));
    // Revue de la PR #153 : les autres réglages passés au renderer, pour que deux lancements différents ne se confondent pas.
    out.emplace_back("cascadeBlend", std::to_string(options.cascadeBlend));
    out.emplace_back("graphCache", onOff(options.graphCache));
    out.emplace_back("fpsLimit", std::to_string(options.fpsLimit));
    out.emplace_back("directPresentation", onOff(options.directPresentation));
    out.emplace_back("hudLevel", std::string(hudLevelName(options.hudLevel)));
    out.emplace_back("debugView", std::string(orosmo::renderer::debugViewName(options.debugView)));
    out.emplace_back("freezeFrustum", onOff(options.freezeFrustum));
    out.emplace_back("transparentShadow", options.transparentShadow ? std::string(orosmo::renderer::transparentShadowModeName(*options.transparentShadow))
                                                                    : std::string("default"));
    return out;
}

} // namespace demo
