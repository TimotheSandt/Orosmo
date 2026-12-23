// Options de lancement de la démo : choix de l'API graphique (--api ou --backend, repli ou --strict-backend), mode d'interface, thème, onglet, mode sans
// fenêtre, capture et dimensions de vue.
#pragma once

#include <orosmo/core/error.hpp>
#include <orosmo/renderer/antialiasing.hpp>
#include <orosmo/renderer/camera_effects.hpp>
#include <orosmo/renderer/debug_view.hpp>
#include <orosmo/renderer/frame_pacing.hpp>
#include <orosmo/renderer/lightmap_settings.hpp>
#include <orosmo/renderer/shadow_feature.hpp>
#include <orosmo/renderer/transparent_shadow.hpp>
#include <orosmo/rhi/device.hpp>
#include <orosmo/rhi/types.hpp>

#include <cstdint>
#include <iosfwd>
#include <optional>
#include <string>
#include <vector>
#include <utility>
#include <string_view>

namespace demo
{

enum class BackendAvailability : std::uint8_t
{
    kAvailable,
    kNotBuilt,
    kUnsupportedPlatform,
};

// --lighting forward|forwardplus (REN-04) : forward (toutes les lumières par fragment, défaut : captures de référence inchangées)
// ou forward+ clusterisé (pré-passe de profondeur, clusters remplis en compute ; repli sur forward si le GPU n'a pas le compute).
enum class LightingMode : std::uint8_t
{
    kForward,
    kForwardPlus,
};

// --shadow-quality low|medium|high (M8) : préréglage des ombres (ShadowSettings passé à ShadowFeature::create). high (défaut)
// est égal à ShadowSettings{}, les réglages du moteur : captures de référence inchangées.
enum class ShadowQuality : std::uint8_t
{
    kLow,
    kMedium,
    kHigh,
};

enum class UiMode : std::uint8_t
{
    kOff,
    kHud,
    kFull,
};

// --hud off|fps|full|graph : niveau du panneau de performances (mode d'interface « hud ») ; Ctrl+F passe au suivant.
enum class HudLevel : std::uint8_t
{
    kOff,   // rien d'affiché
    kFps,   // les FPS seulement
    kFull,  // toutes les mesures (défaut : le contenu du panneau d'avant, complété)
    kGraph, // toutes les mesures + l'historique des temps d'image, en bas à droite
};

// --post none|hdr|bloom|full (REN-17/18) : post-traitements de la scène.
enum class PostMode : std::uint8_t
{
    kNone,  // aucun : scène LDR, image identique à celle d'avant les post-traitements
    kHdr,   // scène HDR + tonemapping ACES (sRGB en sortie)
    kBloom, // kHdr + bloom
    kFull,  // kBloom + exposition automatique, étalonnage par LUT, vignettage
};

// --scene valley | valley-dusk (M15) : paysage à la place de la cour de la démo.
enum class SceneLandscape : std::uint8_t
{
    kNone,       // la cour de la démo (défaut)
    kValley,     // vallée en plein jour, soleil rasant
    kValleyDusk, // même vallée au crépuscule, fenêtres et lanternes allumées
};

// --scene lighting (M10 L9) : effets de l'éclairage avancé montrés par la scène, chacun allumé par défaut et éteint seul par son
// option (on|off) : même caméra, mêmes objets, captures avec et sans comparables (`scene/lighting_scene.hpp`).
struct LightingEffects
{
    bool pointShadows = true;       // L1 --point-shadows : la lampe ponctuelle projette ses ombres (six faces)
    bool areaLights = true;         // L2 --area-lights : néon et disque (LTC) ; off : une ponctuelle à la place de chacun
    bool reflections = true;        // L3 --ssr : réflexions écran (off : le plugin n'est pas créé, ses passes non plus)
    bool softShadows = true;        // L4 --soft-shadows : pénombre variable (PCSS)
    bool emissiveLighting = true;   // L5 --emissive-lighting : le cube qui luit éclaire les autres
    bool globalIllumination = true; // L6 --gi : éclairage global par sondes et sonde de reflet (off : plugin non créé)
    bool bakedLighting = false;     // L7 --baked-lighting : éclairage précalculé et lightmaps (cuits avant par --bake-lighting)
    bool dedicatedShadows = true;   // L8 --dedicated-shadows : chaque pièce du tabouret a son image d'ombre
    // M10 bis L12 (désactivés par défaut : l'image de la démo reste celle d'avant).
    bool giVolumes = false;  // --gi-volumes : un second volume de sondes, plus fin, chevauche le premier (le plus fin l'emporte)
    bool giCascades = false; // --gi-cascades : cascades de sondes qui suivent la caméra (Scene::probeCascades)
    bool halfGi = true;      // --half-gi : éclairage global à demi-résolution (G1312) ; off : pour chaque pixel
    bool halfShadows = true; // --half-shadows : ombres à demi-résolution (G1312) ; off : pour chaque pixel
    bool halfAreaLights = true; // --half-area-lights : lumières de surface sans ombre à demi-résolution (G1380) ; off : pour chaque pixel
    bool halfExactEdges = true; // --half-exact-edges : contours calculés en entier (G1315) ; off : bords rapides
    bool areaShadows = false; // --area-shadows : le disque projette l'ombre du tabouret (G1400 ; mesure d'une lumière de surface ombrée)
    bool glass = true;       // --glass : la boule de verre (transmission) ; off : ni elle ni son socle (mesure du transparent)
};

// --gpu-timings auto|on|off : minuteries GPU du Profiler. auto (défaut) : actives seulement quand un panneau de performances affiche
// des temps GPU (niveaux full et graph du HUD) ; on / off : forcées.
// --upscale (M10 bis L13, REN-20) : mode de mise à l'échelle de la scène vers la taille de sortie.
enum class UpscaleChoice : std::uint8_t
{
    kBilinear, // copie bilinéaire (défaut du moteur)
    kFsr1,     // AMD FidelityFX Super Resolution 1 (EASU + RCAS, M10 bis L4b)
    kTaau,     // TAAU maison (M10 bis L13) : remplace le TAA
};

enum class GpuTimingsMode : std::uint8_t
{
    kAuto,
    kOn,
    kOff,
};

// M10 bis L15 : images d'un --perf-report sans --perf-frames, et part écartée au début (compilation des pipelines, premiers envois).
inline constexpr std::uint32_t kDefaultPerfFrames = 600;
inline constexpr std::uint32_t kMinPerfFrames = 8;
inline constexpr std::uint32_t perfWarmupFrames(std::uint32_t frames) noexcept { return frames / 4; }

struct LaunchOptions
{
    orosmo::rhi::Backend api = orosmo::rhi::Backend::kVulkan; // défaut : Vulkan, repli sur OpenGL s'il ne démarre pas
    bool showHelp = false;
    bool listApis = false;
    bool chooseApiInteractively = false;
    bool apiExplicitlyRequested = false;
    // --strict-backend (RHI-04) : pas de repli sur OpenGL si le backend demandé (Vulkan) est indisponible ; sortie en erreur.
    bool strictBackend = false;
    // --capture <dir> [--capture-frames N] : N images rendues, puis <dir>/scene.png et ui.png écrites, puis sortie (TOOL-03).
    std::string captureDirectory;
    std::uint32_t captureFrames = 10;
    // --headless (PLAT-04) : aucune fenêtre (périphérique hors écran, vue fixe, pas de temps fixe, aucune entrée). La démo
    // rend --capture-frames N images (10 par défaut), enregistre les images si --capture est donné, puis quitte.
    bool headless = false;
    // --vsync [on|off] : présentation synchronisée sur le rafraîchissement de l'écran (activée par défaut ; « --vsync » seul = on ;
    // sans effet en headless). --fps-limit N (10 à 1000) : limite à N images par seconde, vsync coupée ; 0 : pas de limite.
    // --vsync on avec --fps-limit est refusé (deux cadences contradictoires).
    bool vsync = true;
    bool vsyncExplicit = false;
    std::uint32_t fpsLimit = 0;
    // --direct-present on|off (défaut : on) : Vulkan dessine directement dans l'image de la fenêtre (G185) au lieu de copier une
    // image hors écran ; peut scintiller à très haute cadence sans vsync (docs/GAPS.md). Sans effet sur OpenGL et en headless.
    bool directPresentation = true;
    // --frames-in-flight 1|2|3 (A61 G, défaut : 2, rhi::kDefaultFramesInFlight) : images préparées d'avance par le processeur.
    std::uint32_t framesInFlight = orosmo::rhi::kDefaultFramesInFlight;
    // --graph-cache on|off (A61 C, défaut : on) : graphe de passes gardé d'une image à l'autre (off : reconstruit à chaque image).
    bool graphCache = true;
    // --gpu-timings auto|on|off (défaut : auto).
    GpuTimingsMode gpuTimings = GpuTimingsMode::kAuto;
    bool gpuTimingsGiven = false;
    // --perf-report <fichier> [--perf-frames N] (M10 bis L15) : après N images (600 par défaut ; le premier quart ne compte pas), le
    // rapport de performance (JSON, renderer::PerfReport) est écrit dans ce fichier, puis la démo quitte. Chemin relatif : par
    // rapport au dossier de lancement. Minuteries GPU forcées (--gpu-timings on) sauf --gpu-timings off explicite. Refusé avec
    // --capture (deux limites d'images) et avec --bake-lighting.
    std::string perfReport;
    std::uint32_t perfFrames = kDefaultPerfFrames;
    // --ui off|hud|full (défaut : hud).
    UiMode uiMode = UiMode::kHud;
    // --hud off|fps|full|graph (défaut : full, le panneau complet comme avant ; Ctrl+F fait défiler les niveaux).
    HudLevel hudLevel = HudLevel::kFull;
    // --theme dark|light|framed|argile (défaut : dark).
    std::string theme = "dark";
    // --tab scene|widgets|controls|color|windows|layout|themes (défaut : scene).
    std::string tab = "scene";
    // --hover <id> / --click <id> : pointeur simulé pendant --capture (--click exige --capture-frames >= 3, --hover >= 2).
    std::string hoverId;
    std::string clickId;
    // --focus <id> (UI-09) : focus clavier sur ce widget pendant --capture, anneau de focus visible (--capture-frames >= 2).
    std::string focusId;
    // --debug-tools (UI-04, UI-10) : outils de debug ouverts dès le départ (F12 les ouvre ou ferme) ; --debug-tab
    // console|widgets|entities|profiler : onglet affiché (défaut : widgets).
    bool debugTools = false;
    std::string debugTab = "widgets";
    // --size WxH (défaut : 1280x720, minimum : 640x400).
    int width = 1280;
    int height = 720;
    // --instances N (REN-28/30/31) : N objets instanciés autour de la cour (culling, LOD, un draw call par lot). 0 (défaut) : aucun,
    // la scène et les captures de référence sont inchangées.
    std::uint32_t instances = 0;
    // --gpu-driven off|on (REN-29) : les objets de --instances passent par le culling GPU (scène GPU persistante, multi-draw
    // indirect, occlusion Hi-Z). off (défaut) : culling CPU, captures de référence inchangées. Repli sur le CPU sans compute.
    bool gpuDriven = false;
    // --debug-view none|normals|albedo|overdraw|lod|wireframe|motion|uv2|cascades|clusters (REN-35 ; uv2 : M10 L7c-1 ; cascades et
    // clusters : M10 bis, G1043). none (défaut) : image et cibles inchangées.
    orosmo::renderer::DebugView debugView = orosmo::renderer::DebugView::kNone;
    // --freeze-frustum (REN-35) : fige le frustum de culling des objets instanciés dès la première image et le dessine.
    bool freezeFrustum = false;
    // --shadows off|on (REN-06 à 08) : ombres en cascade avec cache. off (défaut) : captures de référence inchangées.
    bool shadows = false;
    bool shadowsGiven = false; // --scene lighting : ombres toujours allumées, --shadows off refusée
    // --shadow-quality low|medium|high (M8) : préréglage des ombres. high (défaut) : ShadowSettings{}, captures inchangées.
    ShadowQuality shadowQuality = ShadowQuality::kHigh;
    // --soft-shadows off|on (M10 L4, REN-09) : pénombre variable (PCSS, ShadowSettings::softShadows). off (défaut) : captures inchangées.
    bool softShadows = false;
    // --contact-shadows off|on (M10 bis L11, REN-08) : ombres de contact du soleil (ShadowSettings::contactShadows ; la profondeur de la
    // scène devient une texture). off (défaut) : captures inchangées.
    bool contactShadows = false;
    // --cascade-blend <0 à 0,5> (M10 bis L11, REN-08) : fondu entre cascades (ShadowSettings::cascadeBlend). 0 (défaut) : captures inchangées.
    float cascadeBlend = 0.0f;
    bool softShadowsGiven = false; // --scene lighting : sans l'option, pénombre variable allumée
    // --post none|hdr|bloom|full (défaut : none, captures de référence inchangées).
    PostMode post = PostMode::kNone;
    // --aa none|fxaa|smaa|taa (REN-19) : anticrénelage. none (défaut) : aucun plugin, captures de référence inchangées.
    orosmo::renderer::AntiAliasingMode antiAliasing = orosmo::renderer::AntiAliasingMode::kNone;
    // --taa-scene-depth on|off (G1436, défaut : off) : le TAA lit la profondeur de la scène au lieu d'un AOV. Demande --aa taa.
    bool taaSceneDepth = false;
    // --taa-stable-clip on|off (G1495, défaut : off) : écrêtage de l'historique insensible aux arrondis. Demande --aa taa ou --upscale taau.
    bool taaStableClip = false;
    // --smaa-on-output on|off (G1491, défaut : off) : le SMAA corrige sur place l'image déjà affichable. Demande --aa smaa.
    bool smaaOnOutput = false;
    // --upscale bilinear|fsr1|taau (M10 bis L13, REN-20) : mise à l'échelle de la scène. bilinear (défaut) : captures de référence
    // inchangées. taau remplace l'anticrénelage (--aa ignoré, voir resolveUpscale) et tourne aussi à l'échelle 1.
    UpscaleChoice upscale = UpscaleChoice::kBilinear;
    // --render-scale S (0,25 à 1) : échelle de rendu de la scène au démarrage, comme le menu de la scène. Absent : celle du menu (1).
    std::optional<float> renderScale;
    // --dof D,N[,F] (REN-20, A162 point 10) : profondeur de champ, mise au point D (m), ouverture N (f-stop, 0,7 à 32), focale F (mm,
    // 1 à 1000 ; absente : déduite du champ de vision). Absente (défaut) : aucun effet, captures de référence inchangées.
    std::optional<orosmo::renderer::DepthOfFieldSettings> depthOfField;
    // --motion-blur S (REN-20) : flou de mouvement, intensité S (fraction de l'obturateur, 0 à 1). Absent (défaut) : aucun effet.
    std::optional<float> motionBlur;
    // --dynamic-resolution MS (REN-20) : résolution dynamique, budget GPU d'une image (ms). Absent (défaut) : échelle du menu.
    std::optional<float> dynamicResolution;
    LightingMode lighting = LightingMode::kForward;
    // --lights N (REN-04/05) : N lumières ponctuelles déterministes au-dessus de la cour, en plus du soleil. 0 (défaut) : aucune.
    std::uint32_t pointLights = 0;
    // --scene default|mixed|anim|valley|valley-dusk (REN-32, R2D-05, M6, M15) : « mixed » ajoute des transparents triés et du 2D dans le
    // monde. Défaut : scène inchangée.
    bool mixedScene = false;
    // --scene anim (M6) : personnage skinné animé (glTF généré puis importé, machine à états, skinning en compute) et foule de
    // mille agents (un draw call par primitive skinnée) ; texture rechargée à chaud. Défaut : scène inchangée.
    bool animScene = false;
    // --scene valley | valley-dusk (M15) : paysage low poly généré par le code à la place de la cour (Fig. 2 et 3 de la vitrine),
    // en plein jour ou au crépuscule.
    SceneLandscape landscape = SceneLandscape::kNone;
    // --scene lighting (M10 L9) : la scène de l'éclairage avancé (API simple, `scene/lighting_scene.hpp`) à la place de la cour.
    // Lit --api, --strict-backend, --headless, --size, --vsync, --capture, --capture-frames, --gpu-timings, --shadow-quality,
    // --soft-shadows et les options de `lighting` ; refuse celles qui changeraient la cour (--instances, --post...).
    bool lightingScene = false;
    LightingEffects lightingEffects{}; // réglés par les options on|off ci-dessus (voir LightingEffects)
    // --bake-lighting (avec --scene lighting) : cuit l'éclairage précalculé de la scène (sondes et lightmaps) dans
    // bin/<type>/baked/m10-lighting.oglight, puis quitte ; --baked-lighting on le lit ensuite.
    bool bakeLighting = false;
    // --lightmapper cpu|gpu|auto (M10 bis L14, avec --bake-lighting) : le traceur des lightmaps (Unity : Lightmapper, Progressive CPU
    // ou GPU). Absent : celui de l'API simple (kCpu, mêmes octets partout).
    std::optional<orosmo::renderer::Lightmapper> lightmapper;
    // --transparent-shadow none|full|masked|dithered (REN-39) : ombre des vitres de --scene mixed avec --shadows on. Absent (défaut) :
    // les vitres ne sont pas des casters (comportement d'avant REN-39, captures de référence inchangées).
    std::optional<orosmo::renderer::TransparentShadowMode> transparentShadow;
    // --sim-agents N [--seed S] [--sim-steps K] (SIM-01, A79 lot L3, choix 8) : mode simulation sans fenêtre NI périphérique
    // graphique. N agents (1 à 1 000 000), graine S (défaut 42), K pas fixes (défaut 1000, au plus 10 000 000), puis
    // l'empreinte de l'état est affichée et la démo quitte. 0 (défaut) : démo normale. --seed et --sim-steps exigent --sim-agents.
    std::uint32_t simAgents = 0;
    std::uint64_t simSeed = 42;
    std::uint64_t simSteps = 1000;
};

// Nom affiché : « OpenGL », « Vulkan », « Metal ».
std::string_view backendDisplayName(orosmo::rhi::Backend api) noexcept;
// « opengl » / « gl », « vulkan » / « vk », « metal » (casse indifférente).
std::optional<orosmo::rhi::Backend> parseBackend(std::string_view value) noexcept;
// « off », « hud », « full » (casse indifférente).
std::optional<UiMode> parseUiMode(std::string_view value) noexcept;
// « off », « fps », « full », « graph » (casse indifférente).
std::optional<HudLevel> parseHudLevel(std::string_view value) noexcept;
// Niveau suivant de Ctrl+F : off -> fps -> full -> graph -> off.
HudLevel nextHudLevel(HudLevel level) noexcept;
std::string_view hudLevelName(HudLevel level) noexcept;
// « auto », « on », « off » (casse indifférente).
std::optional<GpuTimingsMode> parseGpuTimingsMode(std::string_view value) noexcept;
// M10 bis L15 : nom de la scène écrit dans le rapport de --perf-report (default, mixed, anim, valley, valley-dusk, lighting) et
// réglages du lancement qui changent le coût d'une image (nom, valeur ; ordre fixe).
std::string perfSceneName(const LaunchOptions &options);
std::vector<std::pair<std::string, std::string>> perfReportOptions(const LaunchOptions &options);
std::string_view gpuTimingsModeName(GpuTimingsMode mode) noexcept;
// Minuteries GPU voulues : forcées par on / off ; en auto, seulement si le panneau de performances (HUD ou interface complète)
// affiche des temps GPU, c'est-à-dire pour les niveaux full et graph. Pure, testable sans GPU.
bool gpuTimingsWanted(GpuTimingsMode mode, UiMode uiMode, HudLevel level) noexcept;
// Cadence demandée par la ligne de commande : vsync (défaut), limite --fps-limit, ou sans limite (--vsync off).
orosmo::renderer::FramePacing framePacingFor(const LaunchOptions &options) noexcept;
// « none », « hdr », « bloom », « full » (casse indifférente).
std::optional<PostMode> parsePostMode(std::string_view value) noexcept;
std::string_view postModeName(PostMode mode) noexcept;
// « forward », « forwardplus » / « forward+ » (casse indifférente).
std::optional<LightingMode> parseLightingMode(std::string_view value) noexcept;

// « low », « medium », « high » (casse indifférente).
std::optional<ShadowQuality> parseShadowQuality(std::string_view value) noexcept;
std::string_view shadowQualityName(ShadowQuality quality) noexcept;
// Préréglage d'ombres (tableau de docs/05 M8) ; kHigh rend ShadowSettings{}. Les champs hors du tableau gardent les défauts du moteur.
orosmo::renderer::ShadowSettings shadowSettingsForQuality(ShadowQuality quality) noexcept;
// Égalité champ par champ (ShadowSettings n'a pas d'operator==, le moteur n'est pas modifié par cette option).
bool sameShadowSettings(const orosmo::renderer::ShadowSettings &left, const orosmo::renderer::ShadowSettings &right) noexcept;
// Nom du préréglage égal à `settings` (« low », « medium », « high »), sinon « custom » : affiché par le panneau de performances.
std::string_view shadowQualityLabel(const orosmo::renderer::ShadowSettings &settings) noexcept;

// Effets de --scene lighting demandés (--soft-shadows absent : allumée).
LightingEffects lightingEffectsFor(const LaunchOptions &options) noexcept;
// Options de --scene lighting lues, dans l'ordre de LightingEffects : nom (« point-shadows »...) et état. Pour l'aide et le journal.
std::string describeLightingEffects(const LightingEffects &effects);

// Argument inconnu ou valeur invalide : erreur kInvalidArgument (message prêt à afficher).
orosmo::core::Result<LaunchOptions> parseLaunchOptions(int argc, const char *const *argv);
void printUsage(std::ostream &out);
// Menu interactif (--choose-api) : faux si l'entrée est fermée ou le choix inconnu (`selected` inchangé).
bool promptForBackend(std::istream &input, std::ostream &output, orosmo::rhi::Backend &selected);

// Suit les backends compilés dans le RHI (RHI-04) ; Metal n'existe que sur les plateformes Apple.
BackendAvailability backendAvailability(orosmo::rhi::Backend api) noexcept;
bool isBackendAvailable(orosmo::rhi::Backend api) noexcept;
std::string backendAvailabilityMessage(orosmo::rhi::Backend api);

// Décision de sélection du backend (RHI-04), pure : aucune création de périphérique, testable sans GPU.
struct BackendDecision
{
    orosmo::rhi::Backend backend = orosmo::rhi::Backend::kOpenGL; // backend à utiliser (sans objet si `refused`)
    bool fellBack = false;                                       // faux : le backend demandé est utilisé
    bool refused = false;                                        // vrai : aucun backend utilisable, la démo s'arrête
    std::string message;                                         // raison à afficher (vide si le backend demandé est utilisé)
};

// `availability` : état du backend demandé dans cette construction. `failureReason` : raison renvoyée par `createDevice`
// si la création a déjà échoué (vide avant la tentative). Seul Vulkan retombe sur OpenGL, sauf `strict` ; Metal et OpenGL
// indisponibles sont refusés.
BackendDecision resolveBackend(orosmo::rhi::Backend requested, bool strict, BackendAvailability availability, std::string_view failureReason = {});

// --aa taa avec --instances N : refusée jusqu'à M10 bis L10 (les objets instanciés n'écrivaient pas l'AOV de mouvement). Depuis
// L10 (G169), ils l'écrivent : toute demande est gardée telle quelle (`message` vide). Pure, testable sans GPU.
struct AntiAliasingDecision
{
    orosmo::renderer::AntiAliasingMode mode = orosmo::renderer::AntiAliasingMode::kNone;
    std::string message; // vide si la demande est acceptée telle quelle
};
AntiAliasingDecision resolveAntiAliasing(orosmo::renderer::AntiAliasingMode requested, std::uint32_t instances);

// « bilinear », « fsr1 », « taau » (casse indifférente).
std::optional<UpscaleChoice> parseUpscaleChoice(std::string_view value) noexcept;
std::string_view upscaleChoiceName(UpscaleChoice choice) noexcept;
// --upscale taau (M10 bis L13) : le TAAU lit l'AOV de mouvement, écrit aussi par les objets de --instances depuis L10 (G169) :
// accepté. Il remplace l'anticrénelage : --aa demandé en même temps est ignoré (aucun plugin).
// Pure, testable sans GPU ; `message` vide si la demande est acceptée telle quelle.
struct UpscaleDecision
{
    UpscaleChoice upscale = UpscaleChoice::kBilinear;
    orosmo::renderer::AntiAliasingMode antiAliasing = orosmo::renderer::AntiAliasingMode::kNone;
    std::string message;
};
UpscaleDecision resolveUpscale(UpscaleChoice requested, orosmo::renderer::AntiAliasingMode antiAliasing, std::uint32_t instances);

} // namespace demo
