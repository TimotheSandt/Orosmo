#include "support/test_support.hpp"

#include "launch_options.hpp"
#include <orosmo/rhi/device.hpp>

#include <array>
#include <cstdint>
#include <sstream>
#include <string>
#include <tuple>
#include <utility>

namespace tests
{

using demo::BackendAvailability;
using demo::UiMode;
using orosmo::rhi::Backend;

TEST_SUITE("Demo launch options")
{
    TEST_CASE("parse opengl api aliases")
    {
        Assert(demo::parseBackend("opengl").value() == Backend::kOpenGL, "opengl should parse to OpenGL");
        Assert(demo::parseBackend("GL").value() == Backend::kOpenGL, "GL should parse to OpenGL");
    }

    TEST_CASE("parse vulkan and metal api aliases")
    {
        Assert(demo::parseBackend("vk").value() == Backend::kVulkan, "vk should parse to Vulkan");
        Assert(demo::parseBackend("metal").value() == Backend::kMetal, "metal should parse to Metal");
    }

    TEST_CASE("invalid api token is rejected") { Assert(!demo::parseBackend("directx").has_value(), "Unknown API should be rejected"); }

    TEST_CASE("launch options default values")
    {
        const char *argv[] = {"Orosmo"};
        const demo::LaunchOptions options = *demo::parseLaunchOptions(1, argv);
        Assert(options.api == Backend::kVulkan, "Default graphics API is Vulkan (OpenGL is the fallback)");
        Assert(!options.chooseApiInteractively, "Interactive selection should be disabled by default");
        Assert(!options.apiExplicitlyRequested, "Default launch should not mark the API as explicit");
        Assert(options.uiMode == UiMode::kHud, "Default UI mode should be hud");
        AssertEqual(options.theme, std::string("dark"), "Default theme should be dark");
        AssertEqual(options.tab, std::string("scene"), "Default tab should be scene");
        Assert(options.hoverId.empty(), "Hover ID should be empty by default");
        Assert(options.clickId.empty(), "Click ID should be empty by default");
        AssertEqual(options.width, 1280, "Default width should be 1280");
        AssertEqual(options.height, 720, "Default height should be 720");
    }

    TEST_CASE("launch options parse explicit api")
    {
        const char *argv[] = {"Orosmo", "--api=vulkan"};
        const demo::LaunchOptions options = *demo::parseLaunchOptions(2, argv);
        Assert(options.api == Backend::kVulkan, "Explicit API argument should override the default");
        Assert(options.apiExplicitlyRequested, "Explicit API argument should be tracked");
    }

    TEST_CASE("launch options parse chooser flag")
    {
        const char *argv[] = {"Orosmo", "--choose-api"};
        const demo::LaunchOptions options = *demo::parseLaunchOptions(2, argv);
        Assert(options.chooseApiInteractively, "Chooser flag should enable interactive API selection");
    }

    TEST_CASE("launch options reject invalid arguments")
    {
        const char *argv[] = {"Orosmo", "--api", "unknown"};
        const auto parsed = demo::parseLaunchOptions(3, argv);
        Assert(!parsed.has_value(), "An invalid graphics API should be refused");
        Assert(parsed.error().code == orosmo::core::ErrorCode::kInvalidArgument, "the error should say the argument is invalid");
        AssertEqual(parsed.error().message, std::string("Unknown graphics API: unknown"), "the message should name the value");
    }

    TEST_CASE("launch options refuse an unknown argument with its name")
    {
        const char *argv[] = {"Orosmo", "--frobnicate"};
        const auto parsed = demo::parseLaunchOptions(2, argv);
        Assert(!parsed.has_value(), "an unknown argument should be refused");
        AssertEqual(parsed.error().message, std::string("Unknown argument: --frobnicate"), "the message should name the argument");
        const char *missing[] = {"Orosmo", "--api"};
        AssertEqual(demo::parseLaunchOptions(2, missing).error().message, std::string("Missing value after --api"),
                    "a missing value is named");
        const char *removedSeed[] = {"Orosmo", "--seed", "42"};
        Assert(!demo::parseLaunchOptions(3, removedSeed).has_value(), "--seed was removed and must be refused");
    }

    TEST_CASE("--backend is an alias of --api, separate or with =, in any case (RHI-04)")
    {
        const char *separate[] = {"Orosmo", "--backend", "Vulkan"};
        const demo::LaunchOptions a = *demo::parseLaunchOptions(3, separate);
        Assert(a.api == Backend::kVulkan && a.apiExplicitlyRequested, "--backend Vulkan selects Vulkan");
        const char *joined[] = {"Orosmo", "--backend=VK"};
        Assert(demo::parseLaunchOptions(2, joined)->api == Backend::kVulkan, "--backend=VK selects Vulkan");
        const char *gl[] = {"Orosmo", "--backend=OpenGL"};
        Assert(demo::parseLaunchOptions(2, gl)->api == Backend::kOpenGL, "--backend=OpenGL selects OpenGL");
        const char *metal[] = {"Orosmo", "--backend", "METAL"};
        Assert(demo::parseLaunchOptions(3, metal)->api == Backend::kMetal, "Metal parses (it is refused later, at selection)");
        const char *api[] = {"Orosmo", "--api", "VULKAN"};
        Assert(demo::parseLaunchOptions(3, api)->api == Backend::kVulkan, "--api stays and ignores the case");
    }

    TEST_CASE("--backend errors name the flag (RHI-04)")
    {
        const char *missing[] = {"Orosmo", "--backend"};
        AssertEqual(demo::parseLaunchOptions(2, missing).error().message, std::string("Missing value after --backend"), "missing value");
        const char *unknown[] = {"Orosmo", "--backend=directx"};
        const auto parsed = demo::parseLaunchOptions(2, unknown);
        Assert(!parsed.has_value(), "unknown backend is refused");
        AssertEqual(parsed.error().message, std::string("Unknown graphics API: directx"), "unknown backend named");
    }

    TEST_CASE("--strict-backend is off by default (RHI-04)")
    {
        const char *none[] = {"Orosmo"};
        Assert(!demo::parseLaunchOptions(1, none)->strictBackend, "fallback allowed by default");
        const char *strict[] = {"Orosmo", "--backend", "vulkan", "--strict-backend"};
        Assert(demo::parseLaunchOptions(4, strict)->strictBackend, "--strict-backend is parsed");
    }

    TEST_CASE("resolveBackend: an available backend is used as requested (RHI-04)")
    {
        const auto vulkan = demo::resolveBackend(Backend::kVulkan, false, BackendAvailability::kAvailable);
        Assert(vulkan.backend == Backend::kVulkan && !vulkan.fellBack && !vulkan.refused && vulkan.message.empty(), "Vulkan kept");
        const auto gl = demo::resolveBackend(Backend::kOpenGL, true, BackendAvailability::kAvailable);
        Assert(gl.backend == Backend::kOpenGL && !gl.fellBack && !gl.refused, "OpenGL kept");
    }

    TEST_CASE("resolveBackend: Vulkan falls back to OpenGL with the reason, unless strict (RHI-04)")
    {
        const auto notBuilt = demo::resolveBackend(Backend::kVulkan, false, BackendAvailability::kNotBuilt);
        Assert(notBuilt.fellBack && !notBuilt.refused && notBuilt.backend == Backend::kOpenGL, "not compiled: fallback");
        const auto failed = demo::resolveBackend(Backend::kVulkan, false, BackendAvailability::kAvailable, "no Vulkan 1.3 device");
        Assert(failed.fellBack && !failed.refused && failed.backend == Backend::kOpenGL, "creation failed: fallback");
        Assert(failed.message.find("no Vulkan 1.3 device") != std::string::npos, "the reason is shown");
        Assert(failed.message.find("OpenGL") != std::string::npos, "the fallback is named");

        const auto strict = demo::resolveBackend(Backend::kVulkan, true, BackendAvailability::kAvailable, "no Vulkan 1.3 device");
        Assert(strict.refused && !strict.fellBack, "strict: no fallback");
        Assert(strict.message.find("no Vulkan 1.3 device") != std::string::npos, "strict: the reason is shown");
        Assert(demo::resolveBackend(Backend::kVulkan, true, BackendAvailability::kNotBuilt).refused, "strict and not compiled: refused");
    }

    TEST_CASE("resolveBackend: Metal is refused, never replaced (RHI-04)")
    {
        for (const bool strict : {false, true})
        {
            const auto metal = demo::resolveBackend(Backend::kMetal, strict, BackendAvailability::kUnsupportedPlatform);
            Assert(metal.refused && !metal.fellBack, "Metal outside macOS is refused");
            Assert(!metal.message.empty(), "the refusal says why");
        }
        Assert(demo::resolveBackend(Backend::kOpenGL, false, BackendAvailability::kAvailable, "no 4.3 context").refused,
               "OpenGL has no fallback");
    }

    TEST_CASE("backend display names follow the menu order")
    {
        AssertEqual(std::string(demo::backendDisplayName(Backend::kOpenGL)), std::string("OpenGL"), "OpenGL name");
        AssertEqual(std::string(demo::backendDisplayName(Backend::kVulkan)), std::string("Vulkan"), "Vulkan name");
        AssertEqual(std::string(demo::backendDisplayName(Backend::kMetal)), std::string("Metal"), "Metal name");
        std::ostringstream usage;
        demo::printUsage(usage);
        Assert(usage.str().find("Available API names: OpenGL, Vulkan, Metal") != std::string::npos, "the usage lists the API names");
    }

    TEST_CASE("launch options parse capture directory and frame count")
    {
        const char *argv[] = {"Orosmo", "--api", "opengl", "--capture", "out/ref", "--capture-frames", "25"};
        const demo::LaunchOptions options = *demo::parseLaunchOptions(7, argv);
        AssertEqual(options.captureDirectory, std::string("out/ref"), "Capture directory should be parsed");
        AssertEqual(options.captureFrames, 25u, "Capture frame count should be parsed");
    }

    TEST_CASE("launch options parse --shadows on|off; off by default (REN-07)")
    {
        const char *none[] = {"Orosmo"};
        Assert(!demo::parseLaunchOptions(1, none)->shadows, "No shadows by default");
        const char *on[] = {"Orosmo", "--shadows", "on"};
        Assert(demo::parseLaunchOptions(3, on)->shadows, "--shadows on enables them");
        const char *off[] = {"Orosmo", "--shadows", "off"};
        Assert(!demo::parseLaunchOptions(3, off)->shadows, "--shadows off disables them");
        const char *bad[] = {"Orosmo", "--shadows", "maybe"};
        Assert(!demo::parseLaunchOptions(3, bad).has_value(), "An unknown --shadows value is refused");
    }

    TEST_CASE("launch options parse --gpu-driven on|off; off by default (REN-29)")
    {
        const char *none[] = {"Orosmo"};
        Assert(!demo::parseLaunchOptions(1, none)->gpuDriven, "CPU culling by default");
        const char *on[] = {"Orosmo", "--gpu-driven", "on", "--instances", "100000"};
        const auto parsed = demo::parseLaunchOptions(5, on);
        Assert(parsed.has_value() && parsed->gpuDriven && parsed->instances == 100000, "--gpu-driven on with --instances");
        const char *equals[] = {"Orosmo", "--gpu-driven=on"};
        Assert(demo::parseLaunchOptions(2, equals)->gpuDriven, "--gpu-driven=on is accepted");
        const char *off[] = {"Orosmo", "--gpu-driven", "off"};
        Assert(!demo::parseLaunchOptions(3, off)->gpuDriven, "--gpu-driven off keeps the CPU culling");
        const char *bad[] = {"Orosmo", "--gpu-driven", "yes"};
        Assert(!demo::parseLaunchOptions(3, bad).has_value(), "An unknown --gpu-driven value is refused");
        const char *missing[] = {"Orosmo", "--gpu-driven"};
        Assert(!demo::parseLaunchOptions(2, missing).has_value(), "--gpu-driven needs a value");
    }

    TEST_CASE("launch options parse --transparent-shadow; absent by default (REN-39)")
    {
        namespace rd = orosmo::renderer;
        const char *none[] = {"Orosmo"};
        Assert(!demo::parseLaunchOptions(1, none)->transparentShadow.has_value(), "No transparent shadow mode by default");
        const struct
        {
            const char *name;
            rd::TransparentShadowMode mode;
        } cases[] = {{"none", rd::TransparentShadowMode::kNone},
                     {"full", rd::TransparentShadowMode::kFull},
                     {"masked", rd::TransparentShadowMode::kMasked},
                     {"dithered", rd::TransparentShadowMode::kDithered}};
        for (const auto &c : cases)
        {
            const char *argv[] = {"Orosmo", "--scene", "mixed", "--shadows", "on", "--transparent-shadow", c.name};
            const auto parsed = demo::parseLaunchOptions(7, argv);
            Assert(parsed.has_value() && parsed->transparentShadow == c.mode && parsed->mixedScene && parsed->shadows,
                   "--transparent-shadow parses each mode");
        }
        const char *bad[] = {"Orosmo", "--transparent-shadow", "partial"};
        Assert(!demo::parseLaunchOptions(3, bad).has_value(), "An unknown --transparent-shadow value is refused");
        const char *missing[] = {"Orosmo", "--transparent-shadow"};
        Assert(!demo::parseLaunchOptions(2, missing).has_value(), "A missing --transparent-shadow value is refused");
    }

    TEST_CASE("launch options parse --post; none by default (REN-17/18)")
    {
        const char *none[] = {"Orosmo"};
        Assert(demo::parseLaunchOptions(1, none)->post == demo::PostMode::kNone, "No post-processing by default");
        const char *full[] = {"Orosmo", "--post", "FULL", "--scene", "mixed"};
        const auto parsed = demo::parseLaunchOptions(5, full);
        Assert(parsed.has_value() && parsed->post == demo::PostMode::kFull && parsed->mixedScene,
               "--post full combines with --scene mixed");
        const char *bad[] = {"Orosmo", "--post", "filmic"};
        Assert(!demo::parseLaunchOptions(3, bad).has_value(), "unknown post mode is refused");
        const char *missing[] = {"Orosmo", "--post"};
        Assert(!demo::parseLaunchOptions(2, missing).has_value(), "--post needs a value");
    }

    TEST_CASE("launch options parse --aa; none by default (REN-19)")
    {
        using orosmo::renderer::AntiAliasingMode;
        const char *none[] = {"Orosmo"};
        Assert(demo::parseLaunchOptions(1, none)->antiAliasing == AntiAliasingMode::kNone, "No anti-aliasing by default");
        const char *taa[] = {"Orosmo", "--aa", "TAA", "--post", "hdr"};
        const auto parsed = demo::parseLaunchOptions(5, taa);
        Assert(parsed.has_value() && parsed->antiAliasing == AntiAliasingMode::kTaa && parsed->post == demo::PostMode::kHdr,
               "--aa taa combines with --post");
        const char *smaa[] = {"Orosmo", "--aa", "smaa"};
        Assert(demo::parseLaunchOptions(3, smaa)->antiAliasing == AntiAliasingMode::kSmaa, "--aa smaa");
        const char *bad[] = {"Orosmo", "--aa", "msaa"};
        Assert(!demo::parseLaunchOptions(3, bad).has_value(), "unknown anti-aliasing mode is refused");
        const char *missing[] = {"Orosmo", "--aa"};
        Assert(!demo::parseLaunchOptions(2, missing).has_value(), "--aa needs a value");
        // G1436 : profondeur du TAA.
        CHECK(parsed->taaSceneDepth); // défaut
        const char *depth[] = {"Orosmo", "--aa", "taa", "--taa-scene-depth", "off"};
        const auto withDepth = demo::parseLaunchOptions(5, depth);
        REQUIRE(withDepth.has_value());
        CHECK_FALSE(withDepth->taaSceneDepth);
        const char *alone[] = {"Orosmo", "--taa-scene-depth", "on"};
        CHECK_FALSE(demo::parseLaunchOptions(3, alone).has_value());
        const char *replaced[] = {"Orosmo", "--aa", "taa", "--upscale", "taau", "--taa-scene-depth", "on"};
        CHECK_FALSE(demo::parseLaunchOptions(7, replaced).has_value()); // le TAAU remplace le TAA
        const char *badDepth[] = {"Orosmo", "--aa", "taa", "--taa-scene-depth", "maybe"};
        CHECK_FALSE(demo::parseLaunchOptions(5, badDepth).has_value());
        // G1495 : écrêtage stable, pour le TAA et pour le TAAU.
        CHECK(parsed->taaStableClip); // défaut
        for (const auto &[option, mode] : {std::pair{"--aa", "taa"}, std::pair{"--upscale", "taau"}})
        {
            const char *stable[] = {"Orosmo", option, mode, "--taa-stable-clip", "off"};
            const auto withClip = demo::parseLaunchOptions(5, stable);
            REQUIRE(withClip.has_value());
            CHECK_FALSE(withClip->taaStableClip);
        }
        const char *clipAlone[] = {"Orosmo", "--taa-stable-clip", "on"};
        CHECK_FALSE(demo::parseLaunchOptions(3, clipAlone).has_value());
        const char *badClip[] = {"Orosmo", "--aa", "taa", "--taa-stable-clip", "maybe"};
        CHECK_FALSE(demo::parseLaunchOptions(5, badClip).has_value());
        // G1491 : SMAA sur l'image déjà affichable.
        CHECK(parsed->smaaOnOutput); // défaut
        const char *onOutput[] = {"Orosmo", "--aa", "smaa", "--smaa-on-output", "off"};
        const auto withOutput = demo::parseLaunchOptions(5, onOutput);
        REQUIRE(withOutput.has_value());
        CHECK_FALSE(withOutput->smaaOnOutput);
        const char *outputAlone[] = {"Orosmo", "--smaa-on-output", "on"};
        CHECK_FALSE(demo::parseLaunchOptions(3, outputAlone).has_value());
        // Le TAAU remplace `--aa` : `stableClip` vaut alors pour lui ; le SMAA, lui, n'est plus là.
        const char *clipReplaced[] = {"Orosmo", "--aa", "taa", "--upscale", "taau", "--taa-stable-clip", "off"};
        const auto clipForTaau = demo::parseLaunchOptions(7, clipReplaced);
        REQUIRE(clipForTaau.has_value());
        CHECK_FALSE(clipForTaau->taaStableClip);
        const char *outputReplaced[] = {"Orosmo", "--aa", "smaa", "--upscale", "taau", "--smaa-on-output", "on"};
        CHECK_FALSE(demo::parseLaunchOptions(7, outputReplaced).has_value());
    }

    TEST_CASE("launch options parse --instances; none by default (REN-28)")
    {
        const char *none[] = {"Orosmo"};
        AssertEqual(demo::parseLaunchOptions(1, none)->instances, 0u, "No instanced objects by default");
        const char *argv[] = {"Orosmo", "--instances", "10000"};
        AssertEqual(demo::parseLaunchOptions(3, argv)->instances, 10000u, "--instances should be parsed");
        const char *bad[] = {"Orosmo", "--instances", "many"};
        Assert(!demo::parseLaunchOptions(3, bad).has_value(), "A non-numeric --instances is refused");
        const char *missing[] = {"Orosmo", "--instances"};
        Assert(!demo::parseLaunchOptions(2, missing).has_value(), "--instances without a value is refused");
    }

    TEST_CASE("launch options parse --debug-view; none by default (REN-35, G1043)")
    {
        const char *none[] = {"Orosmo"};
        Assert(demo::parseLaunchOptions(1, none)->debugView == orosmo::renderer::DebugView::kNone, "No debug view by default");
        const char *cascades[] = {"Orosmo", "--debug-view", "cascades"};
        Assert(demo::parseLaunchOptions(3, cascades)->debugView == orosmo::renderer::DebugView::kCascades,
               "--debug-view cascades is accepted");
        const char *clusters[] = {"Orosmo", "--debug-view=clusters"};
        Assert(demo::parseLaunchOptions(2, clusters)->debugView == orosmo::renderer::DebugView::kClusters,
               "--debug-view=clusters is accepted");
        const char *uv2[] = {"Orosmo", "--debug-view", "uv2"};
        Assert(demo::parseLaunchOptions(3, uv2)->debugView == orosmo::renderer::DebugView::kLightmapUv,
               "--debug-view uv2 is still accepted");
        const char *bad[] = {"Orosmo", "--debug-view", "maybe"};
        Assert(!demo::parseLaunchOptions(3, bad).has_value(), "An unknown --debug-view value is refused");
        const char *missing[] = {"Orosmo", "--debug-view"};
        Assert(!demo::parseLaunchOptions(2, missing).has_value(), "--debug-view needs a value");
    }

    TEST_CASE("launch options parse --shadow-quality low|medium|high; high by default (M8)")
    {
        const char *none[] = {"Orosmo"};
        Assert(demo::parseLaunchOptions(1, none)->shadowQuality == demo::ShadowQuality::kHigh, "High shadow quality by default");
        const std::pair<const char *, demo::ShadowQuality> cases[] = {{"low", demo::ShadowQuality::kLow},
                                                                      {"medium", demo::ShadowQuality::kMedium},
                                                                      {"high", demo::ShadowQuality::kHigh},
                                                                      {"MeDiUm", demo::ShadowQuality::kMedium}};
        for (const auto &[name, quality] : cases)
        {
            const char *argv[] = {"Orosmo", "--shadow-quality", name};
            const auto parsed = demo::parseLaunchOptions(3, argv);
            Assert(parsed.has_value() && parsed->shadowQuality == quality, "--shadow-quality parses each level (case-insensitive)");
            AssertEqual(std::string(demo::shadowQualityName(quality)),
                        std::string(demo::shadowQualityName(*demo::parseShadowQuality(name))),
                        "parseShadowQuality and shadowQualityName agree");
        }
        const char *equals[] = {"Orosmo", "--shadow-quality=low"};
        Assert(demo::parseLaunchOptions(2, equals)->shadowQuality == demo::ShadowQuality::kLow, "--shadow-quality=low is accepted");
        const char *bad[] = {"Orosmo", "--shadow-quality", "ultra"};
        Assert(!demo::parseLaunchOptions(3, bad).has_value(), "An unknown --shadow-quality is refused");
        const char *missing[] = {"Orosmo", "--shadow-quality"};
        Assert(!demo::parseLaunchOptions(2, missing).has_value(), "--shadow-quality without a value is refused");
    }

    TEST_CASE("launch options parse --soft-shadows off|on; off by default (M10 L4)")
    {
        const char *none[] = {"Orosmo"};
        Assert(!demo::parseLaunchOptions(1, none)->softShadows, "No soft shadows by default");
        const char *on[] = {"Orosmo", "--soft-shadows", "on"};
        Assert(demo::parseLaunchOptions(3, on)->softShadows, "--soft-shadows on");
        const char *off[] = {"Orosmo", "--soft-shadows=off"};
        Assert(!demo::parseLaunchOptions(2, off)->softShadows, "--soft-shadows=off");
        const char *upper[] = {"Orosmo", "--soft-shadows=ON"};
        Assert(demo::parseLaunchOptions(2, upper)->softShadows, "--soft-shadows=ON (case ignored like --vsync)");
        const char *bad[] = {"Orosmo", "--soft-shadows", "maybe"};
        Assert(!demo::parseLaunchOptions(3, bad).has_value(), "An unknown --soft-shadows value is refused");
    }

    TEST_CASE("launch options parse --contact-shadows and --cascade-blend; both off by default (M10 bis L11)")
    {
        const char *none[] = {"Orosmo"};
        Assert(!demo::parseLaunchOptions(1, none)->contactShadows, "No contact shadows by default");
        AssertEqual(demo::parseLaunchOptions(1, none)->cascadeBlend, 0.0f, "No cascade blending by default");
        const char *on[] = {"Orosmo", "--contact-shadows", "on", "--cascade-blend", "0.1"};
        const auto parsed = demo::parseLaunchOptions(5, on);
        Assert(parsed.has_value() && parsed->contactShadows, "--contact-shadows on");
        Assert(parsed.has_value() && parsed->cascadeBlend == 0.1f, "--cascade-blend 0.1");
        const char *off[] = {"Orosmo", "--contact-shadows=OFF", "--cascade-blend=0.5"};
        Assert(!demo::parseLaunchOptions(3, off)->contactShadows, "--contact-shadows=OFF (case ignored)");
        AssertEqual(demo::parseLaunchOptions(3, off)->cascadeBlend, 0.5f, "--cascade-blend=0.5 (upper bound)");
        for (const char *value : {"maybe", "0.6", "-0.1", "0.1x", "nan", " 0.1", "0x1p-3", "+0.1"})
        {
            const char *bad[] = {"Orosmo", "--cascade-blend", value};
            Assert(!demo::parseLaunchOptions(3, bad).has_value(), std::string("--cascade-blend ") + value + " is refused");
        }
        const char *badContact[] = {"Orosmo", "--contact-shadows", "maybe"};
        Assert(!demo::parseLaunchOptions(3, badContact).has_value(), "An unknown --contact-shadows value is refused");
    }

    TEST_CASE("launch options parse --scene lighting and its effects on|off; each one on by default (M10 L9)")
    {
        const char *none[] = {"Orosmo"};
        const auto defaults = demo::parseLaunchOptions(1, none);
        REQUIRE(defaults.has_value());
        Assert(!defaults->lightingScene, "The courtyard by default");
        Assert(!defaults->bakeLighting, "No bake by default");

        const char *scene[] = {"Orosmo", "--scene", "lighting"};
        const auto lighting = demo::parseLaunchOptions(3, scene);
        REQUIRE(lighting.has_value());
        Assert(lighting->lightingScene, "--scene lighting");
        Assert(!lighting->mixedScene && !lighting->animScene && lighting->landscape == demo::SceneLandscape::kNone,
               "--scene lighting alone");
        const demo::LightingEffects all = demo::lightingEffectsFor(*lighting);
        Assert(all.pointShadows && all.areaLights && all.reflections && all.softShadows && all.emissiveLighting && all.globalIllumination &&
                   all.dedicatedShadows && all.glass,
               "Every effect on by default");
        Assert(!all.bakedLighting, "Baked lighting off by default (it needs a bake)");
        AssertEqual(
            demo::describeLightingEffects(all),
            std::string("point-shadows on, area-lights on, ssr on, soft-shadows on, emissive-lighting on, gi on, baked-lighting off, "
                        "dedicated-shadows on, gi-volumes off, gi-cascades off, half-gi on, half-shadows on, half-area-lights on, "
                        "half-exact-edges on, area-shadows off, glass on"),
            "describeLightingEffects");

        // Chaque option éteint son effet seul ; la forme « = » et la casse sont acceptées.
        const std::pair<const char *, bool demo::LightingEffects::*> flags[] = {
            {"--point-shadows", &demo::LightingEffects::pointShadows},
            {"--area-lights", &demo::LightingEffects::areaLights},
            {"--ssr", &demo::LightingEffects::reflections},
            {"--soft-shadows", &demo::LightingEffects::softShadows},
            {"--emissive-lighting", &demo::LightingEffects::emissiveLighting},
            {"--gi", &demo::LightingEffects::globalIllumination},
            {"--dedicated-shadows", &demo::LightingEffects::dedicatedShadows},
            {"--glass", &demo::LightingEffects::glass},
            {"--half-gi", &demo::LightingEffects::halfGi},
            {"--half-shadows", &demo::LightingEffects::halfShadows},
            {"--half-exact-edges", &demo::LightingEffects::halfExactEdges},
        };
        for (const auto &[flag, member] : flags)
        {
            const char *off[] = {"Orosmo", "--scene", "lighting", flag, "off"};
            const auto parsed = demo::parseLaunchOptions(5, off);
            REQUIRE(parsed.has_value());
            const demo::LightingEffects effects = demo::lightingEffectsFor(*parsed);
            Assert(!(effects.*member), std::string(flag) + " off");
            for (const auto &[other, otherMember] : flags)
            {
                if (otherMember != member)
                {
                    Assert(effects.*otherMember, std::string(flag) + " off leaves " + other + " on");
                }
            }
            const std::string equalsForm = std::string(flag) + "=OFF";
            const char *upper[] = {"Orosmo", equalsForm.c_str(), "--scene=lighting"};
            Assert(!(demo::lightingEffectsFor(*demo::parseLaunchOptions(3, upper)).*member), equalsForm);
            const char *bad[] = {"Orosmo", "--scene", "lighting", flag, "maybe"};
            Assert(!demo::parseLaunchOptions(5, bad).has_value(), std::string(flag) + " maybe is refused");
        }
        const char *dynamic[] = {"Orosmo", "--scene", "lighting", "--dynamic-resolution", "15"}; // G1306 : lue par la scène
        const auto dynamicParsed = demo::parseLaunchOptions(5, dynamic);
        REQUIRE(dynamicParsed.has_value());
        Assert(dynamicParsed->dynamicResolution == 15.0f, "--scene lighting --dynamic-resolution 15");
        const char *baked[] = {"Orosmo", "--scene", "lighting", "--baked-lighting", "on"};
        Assert(demo::lightingEffectsFor(*demo::parseLaunchOptions(5, baked)).bakedLighting, "--baked-lighting on");
        // G1380 : allumée au départ ; G1400 : éteinte.
        for (const auto &[flag, value, member] : {std::tuple{"--half-area-lights", "off", &demo::LightingEffects::halfAreaLights},
                                                  std::tuple{"--area-shadows", "on", &demo::LightingEffects::areaShadows}})
        {
            const char *changed[] = {"Orosmo", "--scene", "lighting", flag, value};
            Assert(all.*member != demo::lightingEffectsFor(*demo::parseLaunchOptions(5, changed)).*member, std::string(flag) + " " + value);
        }
        const char *bake[] = {"Orosmo", "--scene", "lighting", "--bake-lighting", "--headless"};
        const auto baking = demo::parseLaunchOptions(5, bake);
        REQUIRE(baking.has_value());
        Assert(baking->bakeLighting && baking->headless, "--bake-lighting --headless");
        Assert(!baking->lightmapper.has_value(), "no --lightmapper: the simple API's (CPU)");
        // M10 bis L14 : --lightmapper cpu|gpu|auto, avec --bake-lighting seulement.
        const char *bakeGpu[] = {"Orosmo", "--scene", "lighting", "--bake-lighting", "--lightmapper", "GPU"};
        const auto bakingGpu = demo::parseLaunchOptions(6, bakeGpu);
        REQUIRE(bakingGpu.has_value());
        Assert(bakingGpu->lightmapper == orosmo::renderer::Lightmapper::kGpu, "--lightmapper GPU");
        const char *bakeAuto[] = {"Orosmo", "--scene", "lighting", "--bake-lighting", "--lightmapper=auto"};
        Assert(demo::parseLaunchOptions(5, bakeAuto)->lightmapper == orosmo::renderer::Lightmapper::kAuto, "--lightmapper=auto");
        const char *badLightmapper[] = {"Orosmo", "--scene", "lighting", "--bake-lighting", "--lightmapper", "cuda"};
        Assert(!demo::parseLaunchOptions(6, badLightmapper).has_value(), "--lightmapper cuda is refused");
        // Revue de la PR #152 : comme les autres options de la scène lighting, la scène d'abord (message qui la nomme), puis
        // --bake-lighting.
        const char *lightmapperWithoutBake[] = {"Orosmo", "--scene", "lighting", "--lightmapper", "gpu"};
        AssertEqual(demo::parseLaunchOptions(5, lightmapperWithoutBake).error().message,
                    std::string("--lightmapper chooses the lightmap baker: it requires --bake-lighting"),
                    "--lightmapper requires --bake-lighting");
        const char *lightmapperWithoutScene[] = {"Orosmo", "--lightmapper", "cpu"};
        AssertEqual(demo::parseLaunchOptions(3, lightmapperWithoutScene).error().message,
                    std::string("--lightmapper requires --scene lighting"), "--lightmapper alone requires --scene lighting");
        const char *bakeLightmapperWithoutScene[] = {"Orosmo", "--bake-lighting", "--lightmapper", "gpu"};
        AssertEqual(demo::parseLaunchOptions(4, bakeLightmapperWithoutScene).error().message,
                    std::string("--lightmapper requires --scene lighting"), "--bake-lighting --lightmapper requires --scene lighting");
        const char *lightmapperOtherScene[] = {"Orosmo", "--scene", "mixed", "--bake-lighting", "--lightmapper", "gpu"};
        AssertEqual(demo::parseLaunchOptions(6, lightmapperOtherScene).error().message,
                    std::string("--lightmapper requires --scene lighting"), "--lightmapper refused with another scene");

        // Les options de la scène exigent la scène ; --soft-shadows reste une option de la cour (éteinte par défaut).
        const char *withoutScene[] = {"Orosmo", "--ssr", "off"};
        const auto refused = demo::parseLaunchOptions(3, withoutScene);
        Assert(!refused.has_value() && refused.error().message.find("--scene lighting") != std::string::npos,
               "--ssr requires --scene lighting");
        const char *bakeWithoutScene[] = {"Orosmo", "--bake-lighting"};
        Assert(!demo::parseLaunchOptions(2, bakeWithoutScene).has_value(), "--bake-lighting requires --scene lighting");
        const char *courtyardSoft[] = {"Orosmo", "--soft-shadows", "on"};
        Assert(demo::parseLaunchOptions(3, courtyardSoft)->softShadows, "--soft-shadows works without --scene lighting");

        // Ce que la scène ne lit pas est refusé ; la cuisson ne se combine pas avec une capture.
        // Chaque refus vient de la règle de la scène (message vérifié), pas d'une autre validation.
        struct CourtyardOnly
        {
            const char *args[5];
            const char *flag;
        };
        const CourtyardOnly courtyardOnly[] = {
            {{"Orosmo", "--scene", "lighting", "--instances", "10"}, "--instances"},
            {{"Orosmo", "--scene", "lighting", "--post", "bloom"}, "--post"},
            {{"Orosmo", "--scene", "lighting", "--aa", "taa"}, "--aa"},
            {{"Orosmo", "--scene", "lighting", "--lights", "4"}, "--lights"},
            {{"Orosmo", "--scene", "lighting", "--debug-view", "normals"}, "--debug-view"},
            {{"Orosmo", "--scene", "lighting", "--freeze-frustum", "--headless"}, "--freeze-frustum"},
            {{"Orosmo", "--scene", "lighting", "--lighting", "forwardplus"}, "--lighting"},
            {{"Orosmo", "--scene", "lighting", "--shadows", "off"}, "--shadows off"},
            {{"Orosmo", "--scene", "lighting", "--contact-shadows", "on"}, "--contact-shadows"},
            {{"Orosmo", "--scene", "lighting", "--cascade-blend", "0.1"}, "--cascade-blend"},
            {{"Orosmo", "--scene", "lighting", "--upscale", "fsr1"}, "--upscale"},
            {{"Orosmo", "--scene", "lighting", "--render-scale", "0.5"}, "--render-scale"},
            {{"Orosmo", "--scene", "lighting", "--dof", "6,2.8"}, "--dof"},
            {{"Orosmo", "--scene", "lighting", "--motion-blur", "0.5"}, "--motion-blur"},
            {{"Orosmo", "--scene", "lighting", "--fps-limit", "30"}, "--fps-limit"},
        };
        for (const auto &[args, flag] : courtyardOnly)
        {
            const auto refusedHere = demo::parseLaunchOptions(5, args);
            Assert(!refusedHere.has_value() && refusedHere.error().message == std::string(flag) + " is not read by --scene lighting",
                   std::string(flag) + " is refused with --scene lighting, by the scene's rule");
        }
        const char *noLimit[] = {"Orosmo", "--scene", "lighting", "--fps-limit", "0"};
        Assert(demo::parseLaunchOptions(5, noLimit).has_value(), "--fps-limit 0 (no limit) is accepted with --scene lighting");
        const char *vsyncOff[] = {"Orosmo", "--scene", "lighting", "--vsync", "off"};
        Assert(demo::parseLaunchOptions(5, vsyncOff).has_value(), "--vsync off is accepted with --scene lighting");
        const char *shadowsOn[] = {"Orosmo", "--scene", "lighting", "--shadows", "on"};
        Assert(demo::parseLaunchOptions(5, shadowsOn).has_value(),
               "--shadows on is accepted with --scene lighting (its shadows are always on)");
        const char *bakeCapture[] = {"Orosmo", "--scene", "lighting", "--bake-lighting", "--capture", "out"};
        Assert(!demo::parseLaunchOptions(6, bakeCapture).has_value(), "--bake-lighting with --capture is refused");
        const char *bakeAndRead[] = {"Orosmo", "--scene", "lighting", "--bake-lighting", "--baked-lighting", "on"};
        Assert(!demo::parseLaunchOptions(6, bakeAndRead).has_value(), "--bake-lighting with --baked-lighting on is refused");
        const char *capture[] = {"Orosmo", "--scene",          "lighting", "--headless", "--capture",
                                 "out",    "--capture-frames", "120",      "--gi",       "off"};
        const auto captured = demo::parseLaunchOptions(10, capture);
        REQUIRE(captured.has_value());
        AssertEqual(captured->captureFrames, 120u, "--capture-frames with --scene lighting");
        Assert(!demo::lightingEffectsFor(*captured).globalIllumination, "--gi off with a capture");
    }

    TEST_CASE("shadow quality presets fill the shadow settings (M8)")
    {
        const orosmo::renderer::ShadowSettings low = demo::shadowSettingsForQuality(demo::ShadowQuality::kLow);
        AssertEqual(low.cascadeResolution, 256u, "low: cascadeResolution");
        AssertEqual(low.cascadeCount, 2u, "low: cascadeCount");
        AssertEqual(low.atlasSize, 1024u, "low: atlasSize");
        AssertEqual(low.spotResolution, 256u, "low: spotResolution");
        AssertEqual(low.pcfRadius, 0, "low: pcfRadius");
        AssertEqual(low.maxDistance, 40.0f, "low: maxDistance");
        Assert(low.cascadeUpdateInterval == std::array<std::uint32_t, orosmo::renderer::kMaxShadowCascades>{1, 4, 8, 16},
               "low: cascadeUpdateInterval");
        AssertEqual(low.maxViewUpdatesPerFrame, 4u, "low: maxViewUpdatesPerFrame");

        const orosmo::renderer::ShadowSettings medium = demo::shadowSettingsForQuality(demo::ShadowQuality::kMedium);
        AssertEqual(medium.cascadeResolution, 512u, "medium: cascadeResolution");
        AssertEqual(medium.cascadeCount, 3u, "medium: cascadeCount");
        AssertEqual(medium.atlasSize, 2048u, "medium: atlasSize");
        AssertEqual(medium.spotResolution, 512u, "medium: spotResolution");
        AssertEqual(medium.pcfRadius, 1, "medium: pcfRadius");
        AssertEqual(medium.maxDistance, 60.0f, "medium: maxDistance");
        Assert(medium.cascadeUpdateInterval == std::array<std::uint32_t, orosmo::renderer::kMaxShadowCascades>{1, 2, 4, 8},
               "medium: cascadeUpdateInterval");
        AssertEqual(medium.maxViewUpdatesPerFrame, 6u, "medium: maxViewUpdatesPerFrame");

        // Les autres champs (biais, fondu, projecteurs...) restent ceux du moteur.
        const orosmo::renderer::ShadowSettings engine{};
        for (const auto &preset : {low, medium})
        {
            AssertEqual(preset.minTileSize, engine.minTileSize, "minTileSize unchanged");
            AssertEqual(preset.splitLambda, engine.splitLambda, "splitLambda unchanged");
            AssertEqual(preset.constantBias, engine.constantBias, "constantBias unchanged");
            AssertEqual(preset.maxSpotShadows, engine.maxSpotShadows, "maxSpotShadows unchanged");
        }
    }

    TEST_CASE("shadow quality high equals the engine defaults ShadowSettings{} (M8)")
    {
        // Le tableau de docs/05 M8 fige le préréglage high ; s'il diverge de ShadowSettings{} (défaut du moteur changé), ce test échoue.
        const orosmo::renderer::ShadowSettings high = demo::shadowSettingsForQuality(demo::ShadowQuality::kHigh);
        const orosmo::renderer::ShadowSettings engine{};
        AssertEqual(high.cascadeResolution, 1024u, "high: cascadeResolution");
        AssertEqual(high.cascadeCount, 4u, "high: cascadeCount");
        AssertEqual(high.atlasSize, 4096u, "high: atlasSize");
        AssertEqual(high.spotResolution, 1024u, "high: spotResolution");
        AssertEqual(high.pcfRadius, 1, "high: pcfRadius");
        AssertEqual(high.maxDistance, 80.0f, "high: maxDistance");
        Assert(high.cascadeUpdateInterval == std::array<std::uint32_t, orosmo::renderer::kMaxShadowCascades>{1, 1, 2, 4},
               "high: cascadeUpdateInterval");
        AssertEqual(high.maxViewUpdatesPerFrame, 8u, "high: maxViewUpdatesPerFrame");
        Assert(demo::sameShadowSettings(high, engine), "high equals ShadowSettings{} field by field");
        AssertEqual(engine.cascadeResolution, 1024u, "engine default: cascadeResolution");
        AssertEqual(engine.cascadeCount, 4u, "engine default: cascadeCount");
        AssertEqual(engine.atlasSize, 4096u, "engine default: atlasSize");
        AssertEqual(engine.spotResolution, 1024u, "engine default: spotResolution");
        AssertEqual(engine.pcfRadius, 1, "engine default: pcfRadius");
        AssertEqual(engine.maxDistance, 80.0f, "engine default: maxDistance");
        Assert(engine.cascadeUpdateInterval == std::array<std::uint32_t, orosmo::renderer::kMaxShadowCascades>{1, 1, 2, 4},
               "engine default: cascadeUpdateInterval");
        AssertEqual(engine.maxViewUpdatesPerFrame, 8u, "engine default: maxViewUpdatesPerFrame");
        // Libellé du panneau de performances, retrouvé depuis les réglages.
        AssertEqual(std::string(demo::shadowQualityLabel(engine)), std::string("high"), "ShadowSettings{} is labelled high");
        AssertEqual(std::string(demo::shadowQualityLabel(demo::shadowSettingsForQuality(demo::ShadowQuality::kLow))), std::string("low"),
                    "low label");
        orosmo::renderer::ShadowSettings custom{};
        custom.pcfRadius = 3;
        AssertEqual(std::string(demo::shadowQualityLabel(custom)), std::string("custom"), "other settings are labelled custom");
    }

    TEST_CASE("launch options parse --lighting and --lights; forward without extra lights by default (REN-04)")
    {
        const char *none[] = {"Orosmo"};
        const demo::LaunchOptions defaults = *demo::parseLaunchOptions(1, none);
        Assert(defaults.lighting == demo::LightingMode::kForward, "Forward lighting by default");
        AssertEqual(defaults.pointLights, 0u, "No point lights by default");
        const char *argv[] = {"Orosmo", "--lighting", "ForwardPlus", "--lights", "1000"};
        const demo::LaunchOptions options = *demo::parseLaunchOptions(5, argv);
        Assert(options.lighting == demo::LightingMode::kForwardPlus, "--lighting forwardplus should be parsed");
        AssertEqual(options.pointLights, 1000u, "--lights should be parsed");
        const char *plus[] = {"Orosmo", "--lighting=forward+"};
        Assert(demo::parseLaunchOptions(2, plus)->lighting == demo::LightingMode::kForwardPlus, "forward+ is an alias");
        const char *bad[] = {"Orosmo", "--lighting", "deferred"};
        Assert(!demo::parseLaunchOptions(3, bad).has_value(), "An unknown lighting mode is refused");
        const char *badCount[] = {"Orosmo", "--lights", "lots"};
        Assert(!demo::parseLaunchOptions(3, badCount).has_value(), "A non-numeric --lights is refused");
        const char *missing[] = {"Orosmo", "--lights"};
        Assert(!demo::parseLaunchOptions(2, missing).has_value(), "--lights without a value is refused");
    }

    TEST_CASE("launch options parse --scene; the default scene is unchanged (R2D-05)")
    {
        const char *none[] = {"Orosmo"};
        Assert(!demo::parseLaunchOptions(1, none)->mixedScene, "The default scene is not the mixed one");
        const char *mixed[] = {"Orosmo", "--scene", "mixed"};
        Assert(demo::parseLaunchOptions(3, mixed)->mixedScene, "--scene mixed is parsed");
        const char *plain[] = {"Orosmo", "--scene", "default"};
        Assert(!demo::parseLaunchOptions(3, plain)->mixedScene, "--scene default is parsed");
        const char *anim[] = {"Orosmo", "--scene", "anim"};
        Assert(demo::parseLaunchOptions(3, anim)->animScene && !demo::parseLaunchOptions(3, anim)->mixedScene,
               "--scene anim is parsed (M6)");
        Assert(!demo::parseLaunchOptions(1, none)->animScene, "The default scene is not the anim one");
        const char *bad[] = {"Orosmo", "--scene", "other"};
        Assert(!demo::parseLaunchOptions(3, bad).has_value(), "An unknown --scene is refused");
    }

    TEST_CASE("launch options default to no capture")
    {
        const char *argv[] = {"Orosmo"};
        const demo::LaunchOptions options = *demo::parseLaunchOptions(1, argv);
        Assert(options.captureDirectory.empty(), "Capture should be off by default");
        AssertEqual(options.captureFrames, 10u, "Capture should default to 10 frames");
    }

    TEST_CASE("launch options parse --ui mode")
    {
        const char *off[] = {"Orosmo", "--ui", "off"};
        const char *hud[] = {"Orosmo", "--ui=hud"};
        const char *full[] = {"Orosmo", "--ui", "FULL"};
        Assert(demo::parseLaunchOptions(3, off)->uiMode == UiMode::kOff, "--ui off should parse to kOff");
        Assert(demo::parseLaunchOptions(2, hud)->uiMode == UiMode::kHud, "--ui=hud should parse to kHud");
        Assert(demo::parseLaunchOptions(3, full)->uiMode == UiMode::kFull, "--ui FULL should parse to kFull");

        const char *invalid[] = {"Orosmo", "--ui", "minimal"};
        const char *missing[] = {"Orosmo", "--ui"};
        Assert(!demo::parseLaunchOptions(3, invalid).has_value(), "Unknown --ui mode should be rejected");
        Assert(demo::parseLaunchOptions(3, invalid).error().code == orosmo::core::ErrorCode::kInvalidArgument,
               "Invalid --ui returns kInvalidArgument");
        Assert(!demo::parseLaunchOptions(2, missing).has_value(), "Missing --ui value should be rejected");
    }

    TEST_CASE("launch options parse --hud level (default full, the previous complete panel)")
    {
        const char *none[] = {"Orosmo"};
        const char *fps[] = {"Orosmo", "--hud", "fps"};
        const char *graph[] = {"Orosmo", "--hud=GRAPH"};
        const char *off[] = {"Orosmo", "--hud", "off"};
        Assert(demo::parseLaunchOptions(1, none)->hudLevel == demo::HudLevel::kFull, "--hud defaults to full");
        Assert(demo::parseLaunchOptions(3, fps)->hudLevel == demo::HudLevel::kFps, "--hud fps should parse to kFps");
        Assert(demo::parseLaunchOptions(2, graph)->hudLevel == demo::HudLevel::kGraph, "--hud=GRAPH should parse to kGraph");
        Assert(demo::parseLaunchOptions(3, off)->hudLevel == demo::HudLevel::kOff, "--hud off should parse to kOff");

        const char *invalid[] = {"Orosmo", "--hud", "all"};
        const char *missing[] = {"Orosmo", "--hud"};
        Assert(!demo::parseLaunchOptions(3, invalid).has_value(), "Unknown --hud level should be rejected");
        Assert(demo::parseLaunchOptions(3, invalid).error().code == orosmo::core::ErrorCode::kInvalidArgument,
               "Invalid --hud returns kInvalidArgument");
        Assert(!demo::parseLaunchOptions(2, missing).has_value(), "Missing --hud value should be rejected");
        std::ostringstream usage;
        demo::printUsage(usage);
        Assert(usage.str().find("--hud off|fps|full|graph") != std::string::npos, "--help documents --hud");
        Assert(usage.str().find("Ctrl+F") != std::string::npos, "--help documents Ctrl+F");
    }

    TEST_CASE("launch options parse --theme")
    {
        const char *dark[] = {"Orosmo", "--theme", "dark"};
        const char *light[] = {"Orosmo", "--theme=light"};
        const char *framed[] = {"Orosmo", "--theme", "FRAMED"};
        AssertEqual(demo::parseLaunchOptions(3, dark)->theme, std::string("dark"), "--theme dark");
        AssertEqual(demo::parseLaunchOptions(2, light)->theme, std::string("light"), "--theme=light");
        AssertEqual(demo::parseLaunchOptions(3, framed)->theme, std::string("framed"), "--theme FRAMED normalizes to lowercase");
        const char *argile[] = {"Orosmo", "--theme", "argile"};
        AssertEqual(demo::parseLaunchOptions(3, argile)->theme, std::string("argile"), "--theme argile");

        const char *invalid[] = {"Orosmo", "--theme", "neon"};
        const char *missing[] = {"Orosmo", "--theme"};
        Assert(!demo::parseLaunchOptions(3, invalid).has_value(), "Unknown --theme should be rejected");
        Assert(!demo::parseLaunchOptions(2, missing).has_value(), "Missing --theme value should be rejected");
    }

    TEST_CASE("launch options parse --tab")
    {
        for (const char *tab : {"scene", "widgets", "controls", "color", "windows", "layout", "themes"})
        {
            const char *argv[] = {"Orosmo", "--tab", tab};
            const auto parsed = demo::parseLaunchOptions(3, argv);
            Assert(parsed.has_value(), std::string("Valid tab should be accepted: ") + tab);
            AssertEqual(parsed->tab, std::string(tab), "Tab value should match");
        }
        const char *upper[] = {"Orosmo", "--tab=WIDGETS"};
        AssertEqual(demo::parseLaunchOptions(2, upper)->tab, std::string("widgets"), "--tab normalizes case");

        const char *invalid[] = {"Orosmo", "--tab", "parameters"};
        const char *missing[] = {"Orosmo", "--tab"};
        Assert(!demo::parseLaunchOptions(3, invalid).has_value(), "Unknown --tab should be rejected");
        Assert(!demo::parseLaunchOptions(2, missing).has_value(), "Missing --tab value should be rejected");
    }

    TEST_CASE("launch options: --focus needs --ui full (revue PR #37)")
    {
        const char *hud[] = {"Orosmo", "--headless", "--capture", "out", "--focus", "detailMedium", "--capture-frames", "2"};
        Assert(!demo::parseLaunchOptions(8, hud).has_value(), "--focus without --ui full must be rejected");
        const char *full[] = {"Orosmo",       "--headless",       "--ui", "full", "--capture", "out", "--focus",
                              "detailMedium", "--capture-frames", "2"};
        auto parsed = demo::parseLaunchOptions(10, full);
        Assert(parsed.has_value(), "--focus with --ui full is accepted");
        AssertEqual(parsed->focusId, std::string("detailMedium"), "--focus should be parsed");
    }

    TEST_CASE("launch options parse --hover and --click")
    {
        const char *hoverArgs[] = {"Orosmo", "--hover", "volume"};
        AssertEqual(demo::parseLaunchOptions(3, hoverArgs)->hoverId, std::string("volume"), "--hover should be parsed");

        const char *clickArgs[] = {"Orosmo", "--click", "openDialog", "--capture-frames", "3"};
        const auto clickParsed = demo::parseLaunchOptions(5, clickArgs);
        Assert(clickParsed.has_value(), "--click with 3 frames should succeed");
        AssertEqual(clickParsed->clickId, std::string("openDialog"), "--click ID should be parsed");

        const char *clickTooFew[] = {"Orosmo", "--click", "openDialog", "--capture-frames", "2"};
        const auto rejected = demo::parseLaunchOptions(5, clickTooFew);
        Assert(!rejected.has_value(), "--click with --capture-frames 2 must be rejected");
        Assert(rejected.error().code == orosmo::core::ErrorCode::kInvalidArgument, "Error code should be kInvalidArgument");

        const char *clickTooFewReversed[] = {"Orosmo", "--capture-frames", "2", "--click", "openDialog"};
        Assert(!demo::parseLaunchOptions(5, clickTooFewReversed).has_value(),
               "--click with --capture-frames 2 must be rejected in any order");

        const char *hoverOneFrame[] = {"Orosmo", "--hover", "volume", "--capture-frames", "1"};
        Assert(!demo::parseLaunchOptions(5, hoverOneFrame).has_value(), "--hover with --capture-frames 1 must be rejected");
        const char *hoverTwoFrames[] = {"Orosmo", "--hover", "volume", "--capture-frames", "2"};
        Assert(demo::parseLaunchOptions(5, hoverTwoFrames).has_value(), "--hover with --capture-frames 2 is accepted");

        const char *missingHover[] = {"Orosmo", "--hover"};
        const char *missingClick[] = {"Orosmo", "--click"};
        Assert(!demo::parseLaunchOptions(2, missingHover).has_value(), "Missing --hover value should be rejected");
        Assert(!demo::parseLaunchOptions(2, missingClick).has_value(), "Missing --click value should be rejected");
    }

    TEST_CASE("launch options parse --size")
    {
        const char *minSize[] = {"Orosmo", "--size", "640x400"};
        const auto parsedMin = demo::parseLaunchOptions(3, minSize);
        Assert(parsedMin.has_value(), "640x400 is the minimum valid size");
        AssertEqual(parsedMin->width, 640, "Min width should be 640");
        AssertEqual(parsedMin->height, 400, "Min height should be 400");

        const char *hdSize[] = {"Orosmo", "--size=1920X1080"};
        const auto parsedHd = demo::parseLaunchOptions(2, hdSize);
        Assert(parsedHd.has_value(), "1920X1080 should be parsed");
        AssertEqual(parsedHd->width, 1920, "HD width");
        AssertEqual(parsedHd->height, 1080, "HD height");

        const char *tooNarrow[] = {"Orosmo", "--size", "639x400"};
        const char *tooShort[] = {"Orosmo", "--size", "640x399"};
        const char *noSep[] = {"Orosmo", "--size", "1280"};
        const char *extraSep[] = {"Orosmo", "--size", "1280x720x1"};
        const char *negative[] = {"Orosmo", "--size", "-800x600"};
        const char *missing[] = {"Orosmo", "--size"};
        for (const auto &args :
             {std::pair<const char *const *, int>{tooNarrow, 3}, {tooShort, 3}, {noSep, 3}, {extraSep, 3}, {negative, 3}, {missing, 2}})
        {
            const auto parsed = demo::parseLaunchOptions(args.second, args.first);
            Assert(!parsed.has_value(), "Invalid --size should be refused");
            Assert(parsed.error().code == orosmo::core::ErrorCode::kInvalidArgument, "Invalid --size should return kInvalidArgument");
        }
    }

    TEST_CASE("launch options parse --headless (PLAT-04)")
    {
        const char *argv[] = {"Orosmo", "--headless", "--capture", "out", "--capture-frames", "3"};
        const demo::LaunchOptions options = *demo::parseLaunchOptions(6, argv);
        Assert(options.headless, "--headless should be parsed");
        AssertEqual(options.captureFrames, 3u, "the frame count is kept in headless mode");
        const char *none[] = {"Orosmo"};
        Assert(!demo::parseLaunchOptions(1, none)->headless, "a window is the default");
    }

    TEST_CASE("launch options: vsync is on by default, --vsync alone is on, --vsync off turns it off")
    {
        const char *none[] = {"Orosmo"};
        const auto defaults = demo::parseLaunchOptions(1, none);
        Assert(defaults->vsync, "vsync is on by default");
        Assert(demo::framePacingFor(*defaults).mode == orosmo::renderer::FramePacingMode::kVSync, "default pacing is vsync");

        const char *alone[] = {"Orosmo", "--vsync"};
        Assert(demo::parseLaunchOptions(2, alone)->vsync, "--vsync alone is on");
        const char *aloneThenOption[] = {"Orosmo", "--vsync", "--headless"};
        const auto followed = demo::parseLaunchOptions(3, aloneThenOption);
        Assert(followed->vsync && followed->headless, "--vsync does not eat the next option");
        const char *on[] = {"Orosmo", "--vsync", "on"};
        Assert(demo::parseLaunchOptions(3, on)->vsync, "--vsync on");
        const char *off[] = {"Orosmo", "--vsync", "off"};
        const auto unlimited = demo::parseLaunchOptions(3, off);
        Assert(!unlimited->vsync, "--vsync off");
        Assert(demo::framePacingFor(*unlimited).mode == orosmo::renderer::FramePacingMode::kUnlimited, "vsync off is unlimited");
        const char *equals[] = {"Orosmo", "--vsync=off"};
        Assert(!demo::parseLaunchOptions(2, equals)->vsync, "--vsync=off");
        const char *bad[] = {"Orosmo", "--vsync=maybe"};
        Assert(!demo::parseLaunchOptions(2, bad).has_value(), "--vsync=maybe is refused");
    }

    TEST_CASE("launch options: --direct-present is on by default, off turns it off, other values are refused")
    {
        const char *none[] = {"Orosmo"};
        Assert(demo::parseLaunchOptions(1, none)->directPresentation, "direct presentation is on by default");
        const char *off[] = {"Orosmo", "--direct-present", "off"};
        const auto copied = demo::parseLaunchOptions(3, off);
        Assert(copied.has_value() && !copied->directPresentation, "--direct-present off");
        const char *on[] = {"Orosmo", "--direct-present=on"};
        const auto direct = demo::parseLaunchOptions(2, on);
        Assert(direct.has_value() && direct->directPresentation, "--direct-present=on");
        const char *bad[] = {"Orosmo", "--direct-present", "maybe"};
        Assert(!demo::parseLaunchOptions(3, bad).has_value(), "--direct-present maybe is refused");
        const char *missing[] = {"Orosmo", "--direct-present"};
        Assert(!demo::parseLaunchOptions(2, missing).has_value(), "--direct-present needs a value");
    }

    TEST_CASE("launch options: --frames-in-flight 1 to 3 (default 2) and --graph-cache on|off (default on), A61 G and C")
    {
        const char *none[] = {"Orosmo"};
        const auto defaults = demo::parseLaunchOptions(1, none);
        Assert(defaults.has_value() && defaults->framesInFlight == 2 && defaults->graphCache,
               "two frames in flight and the graph cache by default");
        for (const char *count : {"1", "2", "3"})
        {
            const char *args[] = {"Orosmo", "--frames-in-flight", count};
            const auto parsed = demo::parseLaunchOptions(3, args);
            Assert(parsed.has_value() && parsed->framesInFlight == static_cast<std::uint32_t>(count[0] - '0'), "--frames-in-flight N");
        }
        for (const char *bad : {"0", "4", "two", "-1"})
        {
            const char *args[] = {"Orosmo", "--frames-in-flight", bad};
            Assert(!demo::parseLaunchOptions(3, args).has_value(), "--frames-in-flight out of range is refused");
        }
        const char *missing[] = {"Orosmo", "--frames-in-flight"};
        Assert(!demo::parseLaunchOptions(2, missing).has_value(), "--frames-in-flight needs a value");
        const char *off[] = {"Orosmo", "--graph-cache=off"};
        const auto uncached = demo::parseLaunchOptions(2, off);
        Assert(uncached.has_value() && !uncached->graphCache, "--graph-cache=off");
        const char *on[] = {"Orosmo", "--graph-cache", "on"};
        Assert(demo::parseLaunchOptions(3, on)->graphCache, "--graph-cache on");
        const char *wrong[] = {"Orosmo", "--graph-cache", "maybe"};
        Assert(!demo::parseLaunchOptions(3, wrong).has_value(), "--graph-cache maybe is refused");
    }

    TEST_CASE("launch options: --fps-limit selects the limited mode")
    {
        const char *limit[] = {"Orosmo", "--fps-limit", "120"};
        const auto options = demo::parseLaunchOptions(3, limit);
        Assert(options.has_value() && options->fpsLimit == 120 && !options->vsync, "--fps-limit 120 turns vsync off");
        const auto pacing = demo::framePacingFor(*options);
        Assert(pacing.mode == orosmo::renderer::FramePacingMode::kLimited && pacing.fpsLimit == 120, "limited at 120 FPS");

        const char *withOff[] = {"Orosmo", "--vsync", "off", "--fps-limit=30"};
        Assert(demo::parseLaunchOptions(4, withOff)->fpsLimit == 30, "--vsync off with --fps-limit is accepted");
        const char *zero[] = {"Orosmo", "--fps-limit", "0"};
        Assert(demo::parseLaunchOptions(3, zero)->fpsLimit == 0, "0 means no limit");
        const char *conflict[] = {"Orosmo", "--vsync", "on", "--fps-limit", "60"};
        Assert(!demo::parseLaunchOptions(5, conflict).has_value(), "--vsync on and --fps-limit contradict each other");
        for (const char *value : {"5", "1001", "abc", "-1"})
        {
            const char *invalid[] = {"Orosmo", "--fps-limit", value};
            Assert(!demo::parseLaunchOptions(3, invalid).has_value(), "invalid --fps-limit value is refused");
        }
        const char *missing[] = {"Orosmo", "--fps-limit"};
        Assert(!demo::parseLaunchOptions(2, missing).has_value(), "--fps-limit needs a value");
    }

    TEST_CASE("M10bis-L15 launch options: --perf-report and --perf-frames, GPU timers on, refused combinations")
    {
        using demo::GpuTimingsMode;
        const char *none[] = {"Orosmo"};
        const auto defaults = demo::parseLaunchOptions(1, none);
        Assert(defaults.has_value() && defaults->perfReport.empty() && defaults->perfFrames == demo::kDefaultPerfFrames,
               "no report by default");

        const char *report[] = {"Orosmo", "--perf-report", "out/perf.json"};
        const auto parsed = demo::parseLaunchOptions(3, report);
        Assert(parsed.has_value(), "--perf-report accepted");
        Assert(parsed->perfReport == "out/perf.json", "file kept as given (resolved against the launch folder by main)");
        Assert(parsed->perfFrames == 600, "600 frames by default");
        Assert(demo::perfWarmupFrames(parsed->perfFrames) == 150, "the first quarter is not measured");
        Assert(parsed->gpuTimings == GpuTimingsMode::kOn, "a report turns the GPU timers on");
        Assert(demo::perfSceneName(*parsed) == "default", "default scene name");

        const char *frames[] = {"Orosmo", "--perf-report", "p.json", "--perf-frames", "120", "--scene", "valley", "--gpu-timings", "off"};
        const auto framed = demo::parseLaunchOptions(9, frames);
        Assert(framed.has_value() && framed->perfFrames == 120, "--perf-frames read");
        Assert(framed->gpuTimings == GpuTimingsMode::kOff, "an explicit --gpu-timings off wins");
        Assert(demo::perfSceneName(*framed) == "valley", "scene name of the report");

        const char *lighting[] = {"Orosmo", "--perf-report", "p.json", "--scene", "lighting", "--ssr", "off"};
        const auto lit = demo::parseLaunchOptions(7, lighting);
        Assert(lit.has_value() && demo::perfSceneName(*lit) == "lighting", "the lighting scene accepts --perf-report");
        const auto options = demo::perfReportOptions(*lit);
        Assert(!options.empty() && options.front().first == "gpuTimings",
               "options in a fixed order (framesInFlight comes from the device)");
        bool effects = false;
        for (const auto &[name, value] : options)
        {
            effects = effects || (name == "effects" && value.find("ssr off") != std::string::npos);
        }
        Assert(effects, "the lighting effects are written in the report");
        const auto courtyard = demo::perfReportOptions(*parsed);
        Assert(courtyard.size() == 28,
               "twenty-eight courtyard settings (REN-20 : dynamicResolution, dof, motionBlur ; G1436 : taaSceneDepth ; "
               "G1495 : taaStableClip ; G1491 : smaaOnOutput)");
        // Revue de la PR #153 : deux lancements qui ne diffèrent que par un réglage passé au renderer ont des options différentes.
        const char *uncached[] = {"Orosmo", "--perf-report", "p.json", "--graph-cache", "off"};
        const auto noCache = demo::parseLaunchOptions(5, uncached);
        Assert(noCache.has_value() && demo::perfReportOptions(*noCache) != courtyard, "--graph-cache off is written in the report");
        for (const auto &[name, value] : courtyard)
        {
            Assert(name != "framesInFlight", "framesInFlight is not taken from the command line");
        }

        const char *missing[] = {"Orosmo", "--perf-report"};
        Assert(!demo::parseLaunchOptions(2, missing).has_value(), "--perf-report needs a file");
        const char *empty[] = {"Orosmo", "--perf-report", ""};
        Assert(!demo::parseLaunchOptions(3, empty).has_value(), "an empty file name is refused");
        const char *alone[] = {"Orosmo", "--perf-frames", "100"};
        Assert(!demo::parseLaunchOptions(3, alone).has_value(), "--perf-frames requires --perf-report");
        for (const char *value : {"0", "7", "100001", "many"})
        {
            const char *bad[] = {"Orosmo", "--perf-report", "p.json", "--perf-frames", value};
            Assert(!demo::parseLaunchOptions(5, bad).has_value(), "invalid --perf-frames refused");
        }
        const char *capture[] = {"Orosmo", "--perf-report", "p.json", "--capture", "dir"};
        Assert(!demo::parseLaunchOptions(5, capture).has_value(), "not with --capture");
        const char *bake[] = {"Orosmo", "--perf-report", "p.json", "--scene", "lighting", "--bake-lighting"};
        Assert(!demo::parseLaunchOptions(6, bake).has_value(), "not with --bake-lighting");
        const char *sim[] = {"Orosmo", "--perf-report", "p.json", "--sim-agents", "10"};
        Assert(!demo::parseLaunchOptions(5, sim).has_value(), "not with --sim-agents");

        std::ostringstream usage;
        demo::printUsage(usage);
        Assert(usage.str().find("--perf-report <file> [--perf-frames N]") != std::string::npos, "usage lists the option");
    }

    TEST_CASE("launch options: --gpu-timings and the automatic decision")
    {
        using demo::GpuTimingsMode;
        using demo::HudLevel;
        const char *none[] = {"Orosmo"};
        Assert(demo::parseLaunchOptions(1, none)->gpuTimings == GpuTimingsMode::kAuto, "auto by default");
        for (const auto &[text, mode] : {std::pair<const char *, GpuTimingsMode>{"auto", GpuTimingsMode::kAuto},
                                         {"ON", GpuTimingsMode::kOn},
                                         {"off", GpuTimingsMode::kOff}})
        {
            const char *argv[] = {"Orosmo", "--gpu-timings", text};
            Assert(demo::parseLaunchOptions(3, argv)->gpuTimings == mode, "--gpu-timings value parsed");
        }
        const char *bad[] = {"Orosmo", "--gpu-timings", "maybe"};
        Assert(!demo::parseLaunchOptions(3, bad).has_value(), "unknown --gpu-timings value is refused");

        // auto : seulement quand un panneau affiche des temps GPU (HUD full / graph).
        Assert(demo::gpuTimingsWanted(GpuTimingsMode::kAuto, UiMode::kHud, HudLevel::kFull), "hud full shows GPU times");
        Assert(demo::gpuTimingsWanted(GpuTimingsMode::kAuto, UiMode::kHud, HudLevel::kGraph), "hud graph shows GPU times");
        Assert(!demo::gpuTimingsWanted(GpuTimingsMode::kAuto, UiMode::kHud, HudLevel::kFps), "hud fps shows none");
        Assert(!demo::gpuTimingsWanted(GpuTimingsMode::kAuto, UiMode::kHud, HudLevel::kOff), "hud off shows none");
        Assert(!demo::gpuTimingsWanted(GpuTimingsMode::kAuto, UiMode::kOff, HudLevel::kFull), "no UI, no panel");
        Assert(demo::gpuTimingsWanted(GpuTimingsMode::kOn, UiMode::kOff, HudLevel::kOff), "on forces the timers");
        Assert(!demo::gpuTimingsWanted(GpuTimingsMode::kOff, UiMode::kHud, HudLevel::kGraph), "off forces them off");
    }

    TEST_CASE("launch options reject invalid capture arguments")
    {
        const char *missingValue[] = {"Orosmo", "--capture"};
        const char *zeroFrames[] = {"Orosmo", "--capture", "x", "--capture-frames", "0"};
        const char *textFrames[] = {"Orosmo", "--capture", "x", "--capture-frames", "ten"};
        for (const auto &args : {std::pair<const char *const *, int>{missingValue, 2}, {zeroFrames, 5}, {textFrames, 5}})
        {
            Assert(!demo::parseLaunchOptions(args.second, args.first).has_value(), "Invalid capture arguments should be refused");
        }
    }

    TEST_CASE("interactive selection accepts valid entries")
    {
        std::istringstream input("2\n");
        std::ostringstream output;
        Backend selectedApi = Backend::kOpenGL;

        Assert(demo::promptForBackend(input, output, selectedApi), "Interactive selection should accept valid choices");
        Assert(selectedApi == Backend::kVulkan, "Choice 2 should map to Vulkan");
    }

    TEST_CASE("interactive selection defaults to opengl on empty entry")
    {
        std::istringstream input("\n");
        std::ostringstream output;
        Backend selectedApi = Backend::kMetal;

        Assert(demo::promptForBackend(input, output, selectedApi), "Empty selection should accept the default");
        Assert(selectedApi == Backend::kVulkan, "Empty selection should default to Vulkan");
    }

    TEST_CASE("interactive selection rejects invalid entries")
    {
        std::istringstream input("42\n");
        std::ostringstream output;
        Backend selectedApi = Backend::kOpenGL;

        Assert(!demo::promptForBackend(input, output, selectedApi), "Interactive selection should reject unknown choices");
        Assert(selectedApi == Backend::kOpenGL, "Rejected choices should not mutate the current API");
    }

    TEST_CASE("opengl backend stays available")
    {
        Assert(demo::backendAvailability(Backend::kOpenGL) == BackendAvailability::kAvailable, "OpenGL backend should remain available");
        Assert(demo::isBackendAvailable(Backend::kOpenGL), "OpenGL should be runnable");
    }

    TEST_CASE("vulkan is selectable since M4 (the RHI backend is compiled); Metal waits for M9")
    {
        Assert(demo::backendAvailability(Backend::kVulkan) == BackendAvailability::kAvailable, "Vulkan is compiled into the RHI since M4");
        Assert(demo::isBackendAvailable(Backend::kVulkan), "Vulkan must be selectable");
        Assert(demo::isBackendAvailable(Backend::kOpenGL), "OpenGL is the RHI backend");
        Assert(!demo::isBackendAvailable(Backend::kMetal), "Metal is not built (M9)");
        Assert(!demo::backendAvailabilityMessage(Backend::kMetal).empty(), "refusing Metal should say why");
    }

    TEST_CASE("--aa taa with --instances is accepted since M10 bis L10 (the instances write motion vectors)")
    {
        using orosmo::renderer::AntiAliasingMode;
        const demo::AntiAliasingDecision accepted = demo::resolveAntiAliasing(AntiAliasingMode::kTaa, 100);
        CHECK((accepted.mode == AntiAliasingMode::kTaa));
        CHECK(accepted.message.empty());
        for (const AntiAliasingMode mode : {AntiAliasingMode::kNone, AntiAliasingMode::kFxaa, AntiAliasingMode::kSmaa})
        {
            const demo::AntiAliasingDecision kept = demo::resolveAntiAliasing(mode, 100);
            CHECK((kept.mode == mode));
            CHECK(kept.message.empty());
        }
        const demo::AntiAliasingDecision taa = demo::resolveAntiAliasing(AntiAliasingMode::kTaa, 0);
        CHECK((taa.mode == AntiAliasingMode::kTaa));
        CHECK(taa.message.empty());
    }

    TEST_CASE("launch options parse --upscale and --render-scale; bilinear and no scale by default (M10 bis L13)")
    {
        const char *none[] = {"Orosmo"};
        const auto defaults = demo::parseLaunchOptions(1, none);
        REQUIRE(defaults.has_value());
        CHECK((defaults->upscale == demo::UpscaleChoice::kBilinear));
        CHECK_FALSE(defaults->renderScale.has_value());
        const char *taau[] = {"Orosmo", "--upscale", "TAAU", "--render-scale=0.5"};
        const auto parsed = demo::parseLaunchOptions(4, taau);
        REQUIRE(parsed.has_value());
        CHECK((parsed->upscale == demo::UpscaleChoice::kTaau));
        REQUIRE(parsed->renderScale.has_value());
        CHECK(*parsed->renderScale == 0.5f);
        const char *fsr[] = {"Orosmo", "--upscale=fsr1", "--render-scale", "0.77"};
        const auto fsrParsed = demo::parseLaunchOptions(4, fsr);
        REQUIRE(fsrParsed.has_value());
        CHECK((fsrParsed->upscale == demo::UpscaleChoice::kFsr1));
        CHECK(*fsrParsed->renderScale == doctest::Approx(0.77f));
        CHECK(demo::upscaleChoiceName(demo::UpscaleChoice::kFsr1) == "fsr1");
        for (const char *bad : {"0.2", "1.5", "abc", "0.5x", ""})
        {
            const char *args[] = {"Orosmo", "--render-scale", bad};
            INFO(bad);
            CHECK_FALSE(demo::parseLaunchOptions(3, args).has_value());
        }
        const char *badMode[] = {"Orosmo", "--upscale", "dlss"};
        CHECK_FALSE(demo::parseLaunchOptions(3, badMode).has_value());
        const char *missing[] = {"Orosmo", "--upscale"};
        CHECK_FALSE(demo::parseLaunchOptions(2, missing).has_value());
    }

    TEST_CASE("launch options parse --dof, --motion-blur and --dynamic-resolution; all off by default; invalid values refused (REN-20)")
    {
        const char *none[] = {"Orosmo"};
        const auto defaults = demo::parseLaunchOptions(1, none);
        REQUIRE(defaults.has_value());
        CHECK_FALSE(defaults->depthOfField.has_value());
        CHECK_FALSE(defaults->motionBlur.has_value());
        CHECK_FALSE(defaults->dynamicResolution.has_value());
        const char *all[] = {"Orosmo", "--dof", "6,2.8,50", "--motion-blur=0.25", "--dynamic-resolution", "12"};
        const auto parsed = demo::parseLaunchOptions(6, all);
        INFO((parsed ? std::string() : parsed.error().message));
        REQUIRE(parsed.has_value());
        REQUIRE(parsed->depthOfField.has_value());
        CHECK(parsed->depthOfField->focusDistance == 6.0f);
        CHECK(parsed->depthOfField->aperture == doctest::Approx(2.8f));
        CHECK(parsed->depthOfField->focalLength == 50.0f);
        CHECK(*parsed->motionBlur == 0.25f);
        CHECK(*parsed->dynamicResolution == 12.0f);
        const char *noFocal[] = {"Orosmo", "--dof=3,1.4"};
        const auto twoValues = demo::parseLaunchOptions(2, noFocal);
        REQUIRE(twoValues.has_value());
        CHECK(twoValues->depthOfField->focalLength == 0.0f); // déduite du champ de vision
        const std::pair<const char *, const char *> refused[] = {
            {"--dof", "6"},
            {"--dof", "6,2.8,50,1"},
            {"--dof", "0,2.8"},
            {"--dof", "6,0.1"},
            {"--dof", "6,2.8,5000"},
            {"--dof", "6;2.8"},
            {"--dof", ""},
            {"--motion-blur", "1.5"},
            {"--motion-blur", "-1"},
            {"--motion-blur", "x"},
            {"--dynamic-resolution", "0"},
            {"--dynamic-resolution", "-3"},
            {"--dynamic-resolution", "5000"},
            {"--dynamic-resolution", "fast"},
        };
        for (const auto &[flag, bad] : refused)
        {
            const char *args[] = {"Orosmo", flag, bad};
            const auto result = demo::parseLaunchOptions(3, args);
            CAPTURE(flag);
            CAPTURE(bad);
            REQUIRE_FALSE(result.has_value());
            CHECK(result.error().message.find(std::string("Invalid value for ") + flag) != std::string::npos);
        }
        for (const char *flag : {"--dof", "--motion-blur", "--dynamic-resolution"})
        {
            const char *missing[] = {"Orosmo", flag};
            CAPTURE(flag);
            CHECK_FALSE(demo::parseLaunchOptions(2, missing).has_value());
        }
        std::ostringstream usage;
        demo::printUsage(usage);
        for (const char *flag : {"--dof D,N[,F]", "--motion-blur S", "--dynamic-resolution MS"})
        {
            CAPTURE(flag);
            CHECK(usage.str().find(flag) != std::string::npos);
        }
        // Rapport de performance : les trois réglages sont écrits (deux lancements différents ne se confondent pas).
        const auto options = demo::perfReportOptions(*parsed);
        const auto value = [&](const char *name)
        {
            for (const auto &[key, text] : options)
            {
                if (key == name)
                {
                    return text;
                }
            }
            return std::string("<absent>");
        };
        CHECK(value("motionBlur").starts_with("0.25"));
        CHECK(value("dynamicResolution").starts_with("12"));
        CHECK(value("dof").starts_with("6."));
        CHECK(demo::perfReportOptions(*defaults) != options);
    }

    TEST_CASE("--upscale taau replaces --aa and is accepted with --instances since M10 bis L10 (M10 bis L13)")
    {
        using orosmo::renderer::AntiAliasingMode;
        const demo::UpscaleDecision plain = demo::resolveUpscale(demo::UpscaleChoice::kTaau, AntiAliasingMode::kNone, 0);
        CHECK((plain.upscale == demo::UpscaleChoice::kTaau));
        CHECK(plain.message.empty());
        const demo::UpscaleDecision withTaa = demo::resolveUpscale(demo::UpscaleChoice::kTaau, AntiAliasingMode::kTaa, 0);
        CHECK((withTaa.upscale == demo::UpscaleChoice::kTaau));
        CHECK((withTaa.antiAliasing == AntiAliasingMode::kNone));
        CHECK(withTaa.message.find("--aa taa") != std::string::npos);
        const demo::UpscaleDecision instanced = demo::resolveUpscale(demo::UpscaleChoice::kTaau, AntiAliasingMode::kFxaa, 10);
        CHECK((instanced.upscale == demo::UpscaleChoice::kTaau)); // les instances écrivent le mouvement (L10, G169)
        CHECK((instanced.antiAliasing == AntiAliasingMode::kNone));
        CHECK(instanced.message.find("--aa fxaa") != std::string::npos);
        const demo::UpscaleDecision fsr = demo::resolveUpscale(demo::UpscaleChoice::kFsr1, AntiAliasingMode::kTaa, 10);
        CHECK((fsr.upscale == demo::UpscaleChoice::kFsr1));
        CHECK((fsr.antiAliasing == AntiAliasingMode::kTaa));
        CHECK(fsr.message.empty());
    }

    TEST_CASE("other backend messages are non-empty")
    {
        Assert(!demo::backendAvailabilityMessage(Backend::kVulkan).empty(), "Vulkan availability message should be present");
        Assert(!demo::backendAvailabilityMessage(Backend::kMetal).empty(), "Metal availability message should be present");
    }

    TEST_CASE("the selectable APIs match the backends compiled into the RHI (RHI-04)")
    {
        Assert(orosmo::rhi::isBackendCompiled(orosmo::rhi::Backend::kOpenGL), "the OpenGL backend is compiled");
        Assert(orosmo::rhi::isBackendCompiled(orosmo::rhi::Backend::kVulkan), "the Vulkan backend is compiled since M4");
        Assert(demo::isBackendAvailable(Backend::kOpenGL) == orosmo::rhi::isBackendCompiled(orosmo::rhi::Backend::kOpenGL),
               "OpenGL availability should follow the RHI");
        Assert(demo::isBackendAvailable(Backend::kVulkan) == orosmo::rhi::isBackendCompiled(orosmo::rhi::Backend::kVulkan),
               "Vulkan availability should follow the RHI");
    }
}

} // namespace tests
