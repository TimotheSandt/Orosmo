#include "scene/lighting_scene.hpp"

#include "demo_game/camera_controller.hpp"
#include "launch_options.hpp"
#include "ui/views/performance_view.gen.h"

#include <orosmo/core/log.hpp>
#include <orosmo/core/profiler.hpp>
#include <orosmo/platform/window.hpp>
#include <orosmo/renderer/gi_feature.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/render_graph.hpp>
#include <orosmo/renderer/scene_renderer.hpp>
#include <orosmo/rhi/device.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <ostream>
#include <string_view>
#include <system_error>
#include <utility>

namespace demo
{

namespace
{

namespace app = orosmo::app;
using oro::Color;
using oro::Entity;
using oro::Key;
using oro::LightMode;
using oro::Shadow;

constexpr Color kWall{0.82f, 0.80f, 0.76f, 1.0f};
constexpr Color kRed{0.80f, 0.12f, 0.10f, 1.0f};
constexpr Color kGreen{0.12f, 0.62f, 0.18f, 1.0f};
constexpr Color kWood{0.60f, 0.42f, 0.25f, 1.0f};
constexpr Color kNeon{1.0f, 0.93f, 0.80f, 1.0f};
constexpr Color kSky{0.70f, 0.82f, 1.0f, 1.0f};
// Vue de départ (placeCamera au démarrage, `R` pour y revenir) : celle de la scène avant la caméra libre (G1297).
constexpr glm::vec3 kCameraPosition{0.0f, 1.9f, 4.9f};
constexpr glm::vec3 kCameraLookAt{0.0f, 1.0f, -0.6f};

class LightingScene final : public oro::Scene
{
  public:
    void start() override
    {
        LightingSetup &setup = data<LightingSetup>();
        effects_ = setup.effects;
        const bool baked = setup.effects.bakedLighting || setup.bake;

        // La boîte : sol brillant (réflexions), mur du fond clair, mur rouge à gauche, vert à droite (la lumière qui rebondit
        // prend leur couleur), ouverte en haut (le soleil entre) et devant (la caméra).
        std::vector<Entity> statics;
        statics.push_back(plane({.size = {4.6f, 1.0f, 4.6f}, .color = Color{0.62f, 0.62f, 0.64f, 1.0f}, .roughness = 0.15f, .metallic = 0.3f}));
        statics.push_back(cube({.position = {0.0f, 1.5f, -2.15f}, .size = {4.6f, 3.0f, 0.3f}, .color = kWall}));
        statics.push_back(cube({.position = {-2.15f, 1.5f, 0.0f}, .size = {0.3f, 3.0f, 4.6f}, .color = kRed}));
        statics.push_back(cube({.position = {2.15f, 1.5f, 0.0f}, .size = {0.3f, 3.0f, 4.6f}, .color = kGreen}));
        // Un poteau haut (pénombre du soleil qui s'élargit vers le haut de son ombre) et une sphère lisse.
        statics.push_back(cube({.position = {-1.0f, 1.1f, -1.1f}, .size = {0.22f, 2.2f, 0.22f}, .color = kWall}));
        statics.push_back(sphere({.position = {-0.35f, 0.45f, 0.35f},
                                  .size = {0.9f, 0.9f, 0.9f},
                                  .color = Color{0.25f, 0.45f, 0.85f, 1.0f},
                                  .roughness = 0.25f}));
        // L5 : un cube qui luit (orange) ; il éclaire le sol et les murs voisins si `emissiveLighting`.
        glow_ = cube({.position = {1.05f, 0.25f, 0.95f},
                      .size = {0.5f, 0.5f, 0.5f},
                      .color = Color::grey,
                      .glow = {Color{1.0f, 0.45f, 0.12f, 1.0f}, 1.6f, effects_.emissiveLighting}});
        statics.push_back(glow_);
        // M10 bis L18 (A153 point 6) : une boule de verre sur un socle, entre la sphère bleue et le cube qui luit : la caméra
        // la voit à hauteur de la pièce, qu'elle réfracte (transmission 1, ior 1,5, volume légèrement teinté) ; posée au sol,
        // elle ne montrerait que le sol. Passes `transmission.copy` et `transmission` du renderer. Décrite par un fichier
        // d'objet (assets/verre.object.json, lu tel quel en debug, compilé en `.asset` par `make release`). Socle et verre
        // hors de `statics` : ils ne cuisent pas de lightmap (la cuisson et ses tests restent ceux de L7c).
        if (effects_.glass)
        {
            cube({.position = {0.3f, 0.3f, 1.75f}, .size = {0.36f, 0.6f, 0.36f}, .color = kWall});
            object("verre", {.position = {0.3f, 0.95f, 1.75f}});
        }
        // L8 : un tabouret (assise, trois pieds fins) dont chaque pièce a son image d'ombre, cadrée sur elle.
        stool_ = {
            cube({.position = {0.95f, 0.75f, -0.85f}, .size = {0.7f, 0.06f, 0.7f}, .color = kWood}),
            cube({.position = {0.67f, 0.37f, -1.13f}, .size = {0.05f, 0.75f, 0.05f}, .color = kWood}),
            cube({.position = {1.23f, 0.37f, -1.13f}, .size = {0.05f, 0.75f, 0.05f}, .color = kWood}),
            cube({.position = {0.95f, 0.37f, -0.57f}, .size = {0.05f, 0.75f, 0.05f}, .color = kWood}),
        };
        for (const Entity &part : stool_)
        {
            part.setInstanced(false);
            statics.push_back(part);
        }

        // L4 : un soleil large de 5 degrés qui entre par le haut.
        sun_ = sunLight({0.35f, -1.0f, -0.45f}, Color{1.0f, 0.97f, 0.90f, 1.0f}, 0.75f);
        sun_.setSourceAngle(5.0f);
        // L1 : une lampe ponctuelle basse, devant la sphère : l'ombre du poteau monte sur le mur du fond, celle de la sphère
        // part vers le mur rouge. La portée règle aussi l'éclat à courte distance (carré inverse ramené à la portée).
        lamp_ = pointLight({-0.1f, 1.2f, 1.6f}, Color{1.0f, 0.85f, 0.65f, 1.0f}, 2.0f, 18.0f);
        lamp_.setSourceRadius(0.05f);
        // L2 : un néon contre le haut du mur du fond, tourné vers la pièce, et un disque froid au-dessus du tabouret. Éteints :
        // une ponctuelle de lumière voisine à la place de chacun (la seule lumière possible avant L2).
        rect_ = areaLight({0.0f, 2.55f, -1.9f}, {0.0f, -0.45f, 1.0f}, 2.4f, 0.18f, kNeon, 6.0f, 12.0f);
        disk_ = diskLight({0.95f, 2.9f, -0.6f}, {0.0f, -1.0f, 0.0f}, 0.3f, kSky, 5.0f, 10.0f);
        // Ombres approchées des lumières de surface coupées : les quatre pièces du tabouret auraient une image dédiée de plus
        // sous chacune, et l'atlas n'aurait plus la place de toutes (le soleil et la lampe montrent déjà les ombres).
        rect_.setShadow(Shadow::NoCast);
        disk_.setShadow(effects_.areaShadows ? Shadow::Cast : Shadow::NoCast); // --area-shadows on (G1400)
        rectStandIn_ = pointLight({0.0f, 2.55f, -1.9f}, kNeon, 0.9f, 12.0f);
        diskStandIn_ = pointLight({0.95f, 2.9f, -0.6f}, kSky, 0.7f, 10.0f);
        ambientLight(0.05f);

        // L6 : la grille de sondes remplit la boîte ; une sonde de reflet au milieu (le sol reflète aussi ce qui sort de l'écran).
        if (effects_.globalIllumination || setup.liveToggles)
        {
            irradianceVolume({-2.0f, 0.0f, -2.0f}, {2.0f, 3.0f, 2.3f}, 0.6f);
            reflectionProbe({0.0f, 1.3f, 0.0f}, {4.0f, 3.0f, 4.6f});
            // M10 bis L12 : un second volume, deux fois plus fin, sur le cube qui luit et la sphère (il l'emporte dans sa boîte,
            // fondu d'une demi-cellule au bord) ; et, en option, les cascades autour de la caméra.
            if (effects_.giVolumes)
                irradianceVolume({-1.2f, 0.0f, -0.4f}, {1.8f, 1.4f, 1.8f}, 0.3f);
            if (effects_.giCascades)
                probeCascades();
        }
        else if (effects_.giVolumes || effects_.giCascades)
            LOG_WARNING("--gi-volumes and --gi-cascades need the global illumination (--gi on) : ignored");

        // L7 : avec l'éclairage précalculé, les lumières sont Mixed (directes en temps réel, rebonds cuits) et chaque forme
        // contribue (elle a sa lightmap). Mêmes réglages pour cuire et pour lire : l'empreinte de la scène doit être la même.
        if (baked)
        {
            for (const Entity &light : {sun_, lamp_, rect_, disk_, rectStandIn_, diskStandIn_})
                light.setLightMode(LightMode::Mixed);
            for (const Entity &shape : statics)
                shape.setContributeGI(true);
            bakedLighting(setup.bakedFile.string());
        }

        placeCamera(kCameraPosition, kCameraLookAt);
        apply();
        if (setup.dynamicResolutionMs && (!setup.dynamicResolutionNeedsGpuTimer || app().device().capabilities().timestampQueries))
        {
            setDynamicResolutionOn(true);
            LOG_INFO("Lighting scene: dynamic resolution ", dynamicResolutionOn() ? "on" : "off", " at start, GPU budget ",
                     *setup.dynamicResolutionMs, " ms (key 8 turns it off)");
        }
        if (setup.hud)
        {
            // Panneau de performances : mêmes vue et niveaux que les autres scènes de la démo, mesures de l'API simple.
            hud_.level = setup.hudLevel;
            hud_.hint = "Esc: quit   Ctrl+F: HUD level   1-7: effects   8: dynamic resolution   R: reset view";
            applyGpuTimings();
            showView(cui::PerformanceView{.stats = &hud_});
        }
        if (setup.liveToggles)
        {
            LOG_INFO("Lighting scene: keys 1 point shadows, 2 area lights, 3 reflections, 4 soft shadows, 5 emissive lighting, "
                     "6 global illumination, 7 dedicated shadows, 8 dynamic resolution; ZQSD, Space up, Left Shift down to move, A faster, E slower, "
                     "right-click held to look, R resets the view, Escape quits");
        }
    }

    void update(float elapsedSeconds) override
    {
        if (keyPressed(Key::Escape))
        {
            quit();
            return;
        }
        if (data<LightingSetup>().hud)
            updateHud(elapsedSeconds);
        if (!data<LightingSetup>().liveToggles)
            return;
        // Caméra libre (G1297) : les mêmes touches et le même comportement que la scène par défaut (Game::cameraController,
        // réutilisé tel quel). En capture, cuisson et sans fenêtre, `liveToggles` est faux : aucune entrée lue, la caméra reste
        // la vue de départ (les captures d'avant, à l'octet).
        if (keyPressed(Key::R))
            placeCamera(kCameraPosition, kCameraLookAt);
        if (orosmo::platform::Window *window = app().window())
            cameraController_.update(*window, app().camera(), elapsedSeconds, window->getWidth(), window->getHeight());
        constexpr std::pair<Key, bool LightingEffects::*> kKeys[] = {
            {Key::Num1, &LightingEffects::pointShadows},     {Key::Num2, &LightingEffects::areaLights},
            {Key::Num3, &LightingEffects::reflections},      {Key::Num4, &LightingEffects::softShadows},
            {Key::Num5, &LightingEffects::emissiveLighting}, {Key::Num6, &LightingEffects::globalIllumination},
            {Key::Num7, &LightingEffects::dedicatedShadows},
        };
        bool changed = false;
        for (const auto &[key, member] : kKeys)
        {
            if (keyPressed(key))
            {
                effects_.*member = !(effects_.*member);
                changed = true;
            }
        }
        if (keyPressed(Key::Num8))
        {
            setDynamicResolutionOn(!dynamicResolutionOn());
            LOG_INFO("Lighting scene: dynamic resolution ", dynamicResolutionOn());
        }
        if (changed)
        {
            apply();
            LOG_INFO("Lighting scene: point shadows ", effects_.pointShadows, ", area lights ", effects_.areaLights, ", reflections ",
                     effects_.reflections, ", soft shadows ", effects_.softShadows, ", emissive lighting ", effects_.emissiveLighting,
                     ", global illumination ", effects_.globalIllumination, ", dedicated shadows ", effects_.dedicatedShadows);
        }
    }

  private:
    // Une image de plus dans l'historique du panneau ; textes refaits environ 4 fois par seconde ; Ctrl+F : niveau suivant.
    void updateHud(float elapsedSeconds)
    {
        if (keyDown(Key::Control) && keyPressed(Key::F))
        {
            hud_.cycleLevel();
            hud_.sinceRefresh = PerformanceStats::kRefreshSeconds; // textes du nouveau niveau dès cette image
            applyGpuTimings();
            LOG_INFO("HUD level: ", hudLevelName(hud_.level));
        }
        const auto now = std::chrono::steady_clock::now();
        const float intervalMs = lastFrame_ ? std::chrono::duration<float, std::milli>(now - *lastFrame_).count() : 0.0f;
        lastFrame_ = now;
        const oro::FrameStats stats = frameStats();
        // GPU : dernière mesure de chaque passe (quelques images de retard) ; 0 sans minuteries GPU (graphe : « n/d »).
        float gpuMs = 0.0f;
        if (app().gpuTimingsActive())
        {
            const orosmo::renderer::RenderGraph &graph = app().scene().renderGraph();
            for (const std::string &pass : graph.executionOrder())
                for (const std::chrono::nanoseconds last : gpuSamples(graph.profilePrefix() + pass, 1))
                    gpuMs += std::chrono::duration<float, std::milli>(last).count();
        }
        // CPU : mise à jour et dessin de l'image précédente, attente comprise (l'API simple ne la sépare pas).
        hud_.pushFrame(static_cast<float>(stats.updateMilliseconds + stats.drawMilliseconds), gpuMs, intervalMs);
        if (hud_.tick(elapsedSeconds, [this] { return samplePerformance(); }))
            writeLightingHudText(hud_.text, sampleLighting(), effects_);
    }

    // Mesures communes à toutes les scènes (FPS, passes, périphérique, résolution, mémoire).
    PerformanceSample samplePerformance()
    {
        PerformanceSample s;
        hud_.fpsFromHistory(s);
        // `frameCpuMs` / `frameWaitMs` restent à 0 : la ligne « Frame » est réécrite par `writeLightingHudText` (l'API simple ne
        // sépare pas l'attente du travail, G1305).
        orosmo::app::Application &application = app();
        if (application.gpuTimingsActive())
        {
            const orosmo::renderer::RenderGraph &graph = application.scene().renderGraph();
            double total = 0.0;
            for (const std::string &pass : graph.executionOrder())
            {
                const std::vector<std::chrono::nanoseconds> samples = gpuSamples(graph.profilePrefix() + pass, orosmo::core::kProfilerBufferSize);
                if (samples.empty())
                    continue; // pas encore de mesure GPU (minuteries tout juste allumées) : passe absente du détail
                std::chrono::nanoseconds sum{0};
                for (const std::chrono::nanoseconds sample : samples)
                    sum += sample;
                const double ms = std::chrono::duration<double, std::milli>(sum).count() / static_cast<double>(samples.size());
                s.gpuPasses.emplace_back(pass, ms);
                total += ms;
            }
            // Les plus chères d'abord : le panneau n'en montre que neuf.
            std::stable_sort(s.gpuPasses.begin(), s.gpuPasses.end(), [](const auto &a, const auto &b) { return a.second > b.second; });
            if (!s.gpuPasses.empty()) // juste après Ctrl+F, rien de mesuré sur le GPU : « n/d », pas une fausse limite
                s.gpuMs = total;
        }
        const orosmo::rhi::Capabilities &caps = application.device().capabilities();
        s.backend = std::string(backendDisplayName(application.backend()));
        s.device = caps.deviceName.empty() ? s.backend : caps.driverVersion.empty() ? caps.deviceName : caps.deviceName + " (" + caps.driverVersion + ")";
        const orosmo::rhi::Extent2D output = application.outputSize();
        s.outputWidth = output.width;
        s.outputHeight = output.height;
        s.renderWidth = static_cast<std::uint32_t>(std::max(application.scene().frameWidth(), 0));
        s.renderHeight = static_cast<std::uint32_t>(std::max(application.scene().frameHeight(), 0));
        s.renderScale = application.scene().renderScale();
        s.pacing = data<LightingSetup>().vsync ? "on" : "off, no limit";
        s.residentMiB = processResidentMiB();
        return s;
    }

    // Mesures propres à cette scène (lignes réécrites par `writeLightingHudText`).
    LightingHudSample sampleLighting()
    {
        LightingHudSample s;
        const oro::FrameStats stats = frameStats();
        s.updateMs = stats.updateMilliseconds;
        s.drawMs = stats.drawMilliseconds;
        s.intervalMs = hud_.shown.fpsAverage > 0.0 ? 1000.0 / hud_.shown.fpsAverage : 0.0;
        s.gpuMs = hud_.shown.gpuMs;
        s.vsync = data<LightingSetup>().vsync;
        s.dynamicResolution = dynamicResolutionOn();
        s.drawCalls = stats.drawCalls;
        s.instances = stats.instances;
        s.shadowDrawCalls = stats.shadowDrawCalls;
        s.lights = static_cast<std::uint32_t>(app().lights().lights().size());
        if (const orosmo::renderer::GiFeature *gi = app().globalIllumination(); gi != nullptr && effects_.globalIllumination)
            s.gi = gi->stats();
#ifdef DEBUG
        s.build = "debug, graphics validation requested"; // couches Vulkan ou GL_KHR_debug ; coupées par le pilote : non vu ici
#else
        s.build = "release";
#endif
        return s;
    }

    // --gpu-timings auto : minuteries GPU aux niveaux qui montrent des temps GPU (full, graph) seulement ; on / off : imposées.
    void applyGpuTimings()
    {
        using orosmo::core::Profiler;
        const GpuTimingsMode mode = data<LightingSetup>().gpuTimings;
        const bool wanted = gpuTimingsWanted(mode, UiMode::kHud, hud_.level);
        if (wanted && !Profiler::GpuTimingsEnabled())
        {
            // Minuteries coupées, `ProfileGPU` a mesuré les passes sur le CPU sous les mêmes clés : seules les mesures reçues après
            // l'allumage sont lues (`gpuSamples`).
            gpuStart_.clear();
            const orosmo::renderer::RenderGraph &graph = app().scene().renderGraph();
            for (const std::string &pass : graph.executionOrder())
                gpuStart_[graph.profilePrefix() + pass] = Profiler::SampleCount(Profiler::MakeKey(graph.profilePrefix() + pass));
        }
        Profiler::SetGpuTimingsEnabled(wanted);
    }

    // Les `wanted` dernières mesures de la minuterie `name` reçues depuis l'allumage des minuteries GPU (au plus).
    std::vector<std::chrono::nanoseconds> gpuSamples(const std::string &name, std::size_t wanted) const
    {
        using orosmo::core::Profiler;
        const Profiler::Key key = Profiler::MakeKey(name);
        const auto start = gpuStart_.find(name);
        const std::uint64_t first = start != gpuStart_.end() ? start->second : 0;
        const std::uint64_t count = Profiler::SampleCount(key);
        if (count <= first)
            return {};
        return Profiler::RecentSamples(key, static_cast<std::size_t>(std::min<std::uint64_t>(count - first, wanted)));
    }

    // Résolution dynamique (REN-20) : la scène est rendue plus petite tant que le GPU dépasse le budget, puis agrandie par FSR 1.
    void setDynamicResolutionOn(bool on)
    {
        const LightingSetup &setup = data<LightingSetup>();
        if (setup.game == nullptr)
            return;
        setup.game->setUpscaler(on ? oro::Upscaler::Fsr1 : oro::Upscaler::Bilinear);
        if (on)
            setup.game->setDynamicResolution(setup.dynamicResolutionMs.value_or(kDefaultDynamicResolutionMs));
        else
            setup.game->disableDynamicResolution();
    }

    // État réel, pas celui demandé : elle reste éteinte si sa création échoue.
    bool dynamicResolutionOn()
    {
        const auto *dynamic = app().dynamicResolution();
        return dynamic != nullptr && dynamic->enabled();
    }

    // Les effets réglés par objet (et, en direct, ceux du jeu).
    void apply()
    {
        const LightingSetup &setup = data<LightingSetup>();
        lamp_.setShadow(effects_.pointShadows ? Shadow::Cast : Shadow::NoCast);
        rect_.setActive(effects_.areaLights);
        disk_.setActive(effects_.areaLights);
        rectStandIn_.setActive(!effects_.areaLights);
        diskStandIn_.setActive(!effects_.areaLights);
        glow_.setEmissiveLighting(effects_.emissiveLighting);
        for (const Entity &part : stool_)
            part.setShadow(effects_.dedicatedShadows ? Shadow::Dedicated : Shadow::Ordinary);
        if (setup.game != nullptr)
        {
            setup.game->setSoftShadows(effects_.softShadows);
            if (setup.liveToggles)
            {
                setup.game->setReflections(effects_.reflections);
                setup.game->setGlobalIllumination(effects_.globalIllumination);
            }
        }
    }

    LightingEffects effects_{};
    Entity sun_, lamp_, rect_, disk_, rectStandIn_, diskStandIn_, glow_;
    std::vector<Entity> stool_;
    CameraController cameraController_; // lié aux touches du clavier et au clic droit dès la construction
    PerformanceStats hud_; // lu par la vue du panneau (retirée avant la fin de la scène : Game, changement de scène)
    std::optional<std::chrono::steady_clock::time_point> lastFrame_;
    std::map<std::string, std::uint64_t> gpuStart_; // mesures de chaque minuterie à l'allumage des minuteries GPU (Ctrl+F)
};

} // namespace

void prepareLightingGame(oro::Game &game, const LightingSetup &setup)
{
    game.addScene<LightingScene>(kLightingSceneName);
    // La démo n'apprend pas de préchargement (API-33) : la scène charge un seul fichier d'objet, la boule de verre, et la démo
    // n'est pas un projet de l'API simple (pas de `make release` qui joue ses scènes, G1219).
    game.setLearnPreload(false);
    LightingSetup &stored = game.data<LightingSetup>();
    stored = setup;
    stored.game = &game;
    game.enableShadows(setup.shadowQuality);
    game.setSoftShadows(setup.effects.softShadows);
    game.setShadowHalfResolution(setup.effects.halfShadows);
    game.setAreaLightHalfResolution(setup.effects.halfAreaLights);
    game.setHalfResolutionEdges(setup.effects.halfExactEdges ? oro::HalfResolutionEdges::Exact : oro::HalfResolutionEdges::Fast);
    // Pour mesurer le coût d'un effet, il n'est pas créé du tout quand il est éteint ; avec les touches, il l'est toujours.
    if (setup.effects.reflections || setup.liveToggles)
        game.enableReflections(oro::ReflectionQuality::High);
    if (setup.effects.globalIllumination || setup.liveToggles)
        game.enableGlobalIllumination(oro::GlobalIlluminationQuality::Medium);
    game.setGlobalIlluminationHalfResolution(setup.effects.halfGi);
    if (setup.effects.bakedLighting || setup.bake)
        game.enableBakedLighting(oro::BakedLightingQuality::Medium);
}

std::string frameLimitText(double intervalMs, std::optional<double> gpuMs, bool vsync)
{
    char buffer[160];
    if (!gpuMs || intervalMs <= 0.0)
        std::snprintf(buffer, sizeof buffer, "Limit: n/d (no GPU timers)%s", vsync ? "   vsync on" : "");
    else if (*gpuMs >= 0.85 * intervalMs)
        std::snprintf(buffer, sizeof buffer, "Limit: GPU (passes %.2f of %.2f ms)", *gpuMs, intervalMs);
    else if (vsync)
        std::snprintf(buffer, sizeof buffer, "Limit: vsync or CPU (GPU %.2f of %.2f ms; --vsync off to see)", *gpuMs, intervalMs);
    else
        std::snprintf(buffer, sizeof buffer, "Limit: CPU (GPU busy %.2f of %.2f ms)", *gpuMs, intervalMs);
    return buffer;
}

void writeLightingHudText(PerformanceText &text, const LightingHudSample &s, const LightingEffects &effects)
{
    char buffer[256];
    std::snprintf(buffer, sizeof buffer, "Frame: update %.2f ms   draw %.2f ms (vsync and GPU waits included)", s.updateMs, s.drawMs);
    text.frame = buffer;
    if (s.gpuMs)
    {
        std::snprintf(buffer, sizeof buffer, "GPU (sum of passes): %.2f ms", *s.gpuMs);
        text.gpu = buffer;
    }
    else
        text.gpu = "GPU (sum of passes): n/d";
    text.cpu = frameLimitText(s.intervalMs, s.gpuMs, s.vsync) + "   build " + s.build;
    std::snprintf(buffer, sizeof buffer, "Draws: scene %u (%u instanced shapes)   shadows %u", s.drawCalls, s.instances, s.shadowDrawCalls);
    text.draws = buffer;
    if (s.gi)
    {
        std::snprintf(buffer, sizeof buffer, "Lights %u   GI %s: %u grids, captured %u probes + %u reflections this frame, %llu wakeups",
                      s.lights, s.gi->updating ? "updating" : "at rest", s.gi->grids, s.gi->probesCaptured, s.gi->reflectionsCaptured,
                      static_cast<unsigned long long>(s.gi->wakeups));
    }
    else
        std::snprintf(buffer, sizeof buffer, "Lights %u   GI off", s.lights);
    text.objects = buffer;
    const auto onOff = [](bool on) { return on ? "on" : "off"; };
    std::snprintf(buffer, sizeof buffer, "Effects (1-7): point shadows %s  area %s  SSR %s  soft %s  emissive %s  GI %s  dedicated %s   (8) dynamic res. %s",
                  onOff(effects.pointShadows), onOff(effects.areaLights), onOff(effects.reflections), onOff(effects.softShadows),
                  onOff(effects.emissiveLighting), onOff(effects.globalIllumination), onOff(effects.dedicatedShadows), onOff(s.dynamicResolution));
    text.modes = buffer;
    // Historique (niveau graph) : le temps CPU poussé est mise à jour + dessin, attente comprise.
    constexpr std::string_view kCpuGraph = "CPU work (ms):";
    if (text.cpuGraph.starts_with(kCpuGraph))
        text.cpuGraph = "CPU update + draw (ms):" + text.cpuGraph.substr(kCpuGraph.size());
}

double percentileOf(std::vector<double> values, double fraction)
{
    if (values.empty())
        return 0.0;
    const double clamped = std::clamp(fraction, 0.0, 1.0);
    const auto rank = static_cast<std::size_t>(clamped * static_cast<double>(values.size() - 1));
    const auto at = values.begin() + static_cast<std::ptrdiff_t>(rank);
    std::nth_element(values.begin(), at, values.end());
    return *at;
}

double medianOf(std::vector<double> values)
{
    if (values.empty())
        return 0.0;
    const auto middle = values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2);
    std::nth_element(values.begin(), middle, values.end());
    return *middle;
}

void printPassTimes(std::ostream &out, const std::vector<PassTime> &passes, TimerSource source)
{
    // Les clés portent la source : des temps CPU (repli sans horodatages) ne se lisent jamais comme des temps GPU.
    const char *prefix = source == TimerSource::kGpu ? "gpu" : "cpu";
    double total = 0.0;
    double low = 0.0;
    out << "Perf: pass timers source=" << prefix << '\n';
    out << std::fixed << std::setprecision(4);
    for (const PassTime &pass : passes)
    {
        out << "Perf: pass " << pass.name << ' ' << prefix << "MedianMs=" << pass.medianMs << ' ' << prefix << "LowMs=" << pass.lowMs
            << '\n';
        total += pass.medianMs;
        low += pass.lowMs;
    }
    out << "Perf: passes total " << prefix << "MedianMs=" << total << ' ' << prefix << "LowMs=" << low << '\n';
    out.unsetf(std::ios::floatfield);
}

std::optional<float> startingDynamicResolutionMs(const LightingRun &run)
{
    if (run.dynamicResolutionMs)
        return run.dynamicResolutionMs;
    const bool played = !run.headless && run.captureDirectory.empty() && !run.setup.bake;
    const bool measured = !run.perfReport.empty() || run.gpuTimings;
    return played && !measured ? std::optional<float>(kDefaultDynamicResolutionMs) : std::nullopt;
}

int runLightingDemo(const LightingRun &run)
{
    app::ApplicationSettings settings;
    settings.title = "Orosmo - M10 lighting";
    settings.width = run.width;
    settings.height = run.height;
    settings.backend = run.backend;
    settings.backendFallback = run.backendFallback;
    settings.headless = run.headless;
    settings.windowed = true;
    settings.vsync = run.vsync && !run.headless;
    // Panneau de performances : en fenêtre seulement, ni capture, ni cuisson, ni --perf-report (images et mesures d'avant).
    const bool liveToggles = !run.headless && run.captureDirectory.empty() && !run.setup.bake;
    const bool hud = run.hud && liveToggles && run.perfReport.empty();
    settings.ui = hud;
    settings.theme = "themes/hud.json";
    settings.gpuTimings = run.gpuTimings || (hud && run.gpuTimingsMode != GpuTimingsMode::kOff);
    settings.bakeLighting = run.setup.bake;
    settings.lightmapper = run.setup.lightmapper; // M10 bis L14 : --lightmapper
#ifdef DEBUG
    settings.validation = true;
#else
    settings.validation = false;
#endif
    settings.syncValidation = !liveToggles; // en fenêtre, trop chère pour jouer (G1307) ; captures, cuisson, sans fenêtre : gardée
    // Sans fenêtre (ou pour une capture) : `frames` images, puis arrêt. La cuisson s'arrête d'elle-même une fois écrite.
    if (!run.setup.bake && (run.headless || !run.captureDirectory.empty()))
        settings.frames = run.frames;
    // M10 bis L15 : --perf-report : `perfFrames` images (avec ou sans fenêtre), le premier quart écarté, rapport écrit à l'arrêt.
    if (!run.perfReport.empty())
    {
        settings.frames = run.perfFrames;
        settings.perfReport = run.perfReport;
        settings.perfWarmupFrames = perfWarmupFrames(run.perfFrames);
        settings.perfScene = std::string(kLightingSceneName);
        settings.perfOptions = run.perfOptions;
        settings.perfGpuTimings = run.gpuTimings; // --gpu-timings off explicite respecté (on par défaut avec --perf-report)
    }

    settings.readableOutput = !run.captureDirectory.empty(); // G1346 : l'image n'est relue que pour --capture
    oro::Game game(settings);
    LightingSetup setup = run.setup;
    setup.liveToggles = liveToggles;
    setup.hud = hud;
    setup.hudLevel = run.hudLevel;
    setup.gpuTimings = run.gpuTimings ? GpuTimingsMode::kOn : run.gpuTimingsMode;
    setup.vsync = settings.vsync;
    // Jouée en fenêtre : allumée d'office (touche 8 : éteinte), sans elle un GPU intégré reste loin de 60 images par seconde (G1306).
    setup.dynamicResolutionMs = startingDynamicResolutionMs(run);
    setup.dynamicResolutionNeedsGpuTimer = !run.dynamicResolutionMs;
    prepareLightingGame(game, setup);

    auto created = app::Application::create(game.settings());
    if (!created)
    {
        LOG_ERROR(1, created.error().message);
        std::cerr << created.error().message << '\n';
        return EXIT_FAILURE;
    }
    app::Application &application = **created;
    if (auto attached = game.attach(application, kLightingSceneName); !attached)
    {
        LOG_ERROR(1, attached.error().message);
        std::cerr << attached.error().message << '\n';
        return EXIT_FAILURE;
    }
    LOG_INFO("Lighting scene on ", backendDisplayName(application.backend()), ", GPU pass timers ",
             application.gpuTimingsActive() ? "on" : "off");

    // Le shader de la scène est cher et les objets se cachent : la pré-passe (REN-04) n'éclaire que les pixels visibles (G1306).
    application.scene().setDepthPrepass(true);

    bool ok = true;
    if (run.setup.bake)
    {
        // Cuisson : `run` s'arrête quand le fichier est écrit et rend faux s'il ne l'est pas.
        ok = application.run();
        if (ok)
            LOG_INFO("Lighting scene: baked lighting written to ", run.setup.bakedFile.string());
    }
    else
    {
        // Temps GPU de chaque passe, image après image ; seules les images de la seconde moitié (sans fenêtre) ou après les
        // 120 premières (fenêtre) comptent : compilation des pipelines et convergence de l'éclairage global écartées.
        const std::uint64_t firstMeasured = settings.frames > 0 ? settings.frames / 2 : 120;
        const std::string prefix = application.scene().renderGraph().profilePrefix();
        std::map<std::string, std::vector<double>> samples;
        std::vector<std::string> order;
        // Source des temps relevée à chaque image mesurée : une seule image sans minuteries GPU étiquette le tout `cpu`.
        bool gpuEveryMeasuredFrame = true;
        for (std::uint64_t frame = 0;; ++frame)
        {
            auto continued = application.frame();
            if (!continued)
            {
                LOG_ERROR(1, "Frame failed: ", continued.error().message);
                std::cerr << "Frame failed: " << continued.error().message << '\n';
                ok = false;
                break;
            }
            if (!*continued)
                break;
            if (!run.gpuTimings || frame < firstMeasured)
                continue;
            gpuEveryMeasuredFrame = gpuEveryMeasuredFrame && application.gpuTimingsActive();
            for (const std::string &pass : application.scene().renderGraph().executionOrder())
            {
                const auto time = orosmo::core::Profiler::GetLastTime(prefix + pass);
                if (time.count() <= 0)
                    continue;
                auto [it, inserted] = samples.try_emplace(pass);
                if (inserted)
                    order.push_back(pass);
                it->second.push_back(std::chrono::duration<double, std::milli>(time).count());
            }
        }
        application.device().waitIdle();
        if (ok && !run.captureDirectory.empty())
        {
            auto image = application.readOutput();
            std::error_code ec;
            std::filesystem::create_directories(run.captureDirectory, ec);
            auto saved = ec      ? orosmo::core::Result<>(orosmo::core::makeError(orosmo::core::ErrorCode::kIo, "cannot create " + run.captureDirectory + ": " + ec.message()))
                         : image ? orosmo::renderer::savePng(*image, std::filesystem::path(run.captureDirectory) / "scene.png")
                                 : orosmo::core::Result<>(std::unexpected(image.error()));
            if (!saved)
            {
                LOG_ERROR(1, "Lighting scene capture: ", saved.error().message);
                std::cerr << "Lighting scene capture: " << saved.error().message << '\n';
                ok = false;
            }
            else
                LOG_INFO("Lighting scene: captured ", (std::filesystem::path(run.captureDirectory) / "scene.png").string());
        }
        if (run.gpuTimings)
        {
            std::vector<PassTime> passes;
            for (const std::string &name : order)
                passes.push_back({name, medianOf(samples[name]), percentileOf(samples[name], 0.1)});
            const bool gpuTimes = gpuEveryMeasuredFrame && application.gpuTimingsActive();
            if (!gpuTimes)
                std::cout << "Perf: GPU timers unavailable (no timestamp queries): CPU times of the passes\n";
            // L'éclairage global travaille-t-il encore (M10 L6b : les sondes se rendorment une fois la lumière stable) ?
            if (const orosmo::renderer::GiFeature *gi = application.globalIllumination())
            {
                const orosmo::renderer::GiStats &stats = gi->stats();
                std::cout << "Perf: gi updating=" << (stats.updating ? 1 : 0) << " wakeups=" << stats.wakeups
                          << " probeUpdates=" << stats.probeUpdates << " probesCaptured=" << stats.probesCaptured
                          << " reflectionsCaptured=" << stats.reflectionsCaptured << " grids=" << stats.grids << '\n';
            }
            printPassTimes(std::cout, passes, gpuTimes ? TimerSource::kGpu : TimerSource::kCpu);
            std::cout.flush();
        }
    }
    if (!game.error().empty())
    {
        LOG_ERROR(1, "Lighting scene: ", game.error());
        std::cerr << "Lighting scene: " << game.error() << '\n';
        ok = false;
    }
    if (application.device().validationErrorCount() != 0)
    {
        LOG_ERROR(1, "Lighting scene: ", application.device().validationErrorCount(), " graphics validation message(s)");
        ok = false;
    }
    game.detach();
    if (hud)
        orosmo::core::Profiler::SetGpuTimingsEnabled(true); // le panneau a pu les couper (Ctrl+F) : réglage global rendu
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}

} // namespace demo
