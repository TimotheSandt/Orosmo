// REN-01 : plugins de rendu (docs/03 §11, « render features »). Un plugin ajoute ses passes au graphe de l'image sans modifier le
// cœur du renderer : ombres, post-traitements, interface, et plus tard voxels ou ray tracing (règle 14). `SceneRenderer` appelle,
// à chaque `endFrame`, `prepare` de chaque plugin enregistré, puis (quand le graphe est reconstruit, A61 C : voir `passSignature`)
// `declarePasses` de chacun, APRÈS avoir déclaré ses propres passes (scène, mise à l'échelle, génération d'images, historique) et
// AVANT ses `IPostProcessPass`, puis `frameEnded` de chacun.
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/aov.hpp"
#include "orosmo/renderer/blend_mode.hpp"
#include "orosmo/renderer/frame_data.hpp"
#include "orosmo/renderer/render_graph.hpp"
#include "orosmo/renderer/shader_library.hpp"
#include "orosmo/rhi/capabilities.hpp"
#include "orosmo/rhi/types.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace orosmo::renderer
{

class Mesh;
class RenderFeature;
class SceneRenderer;
struct HalfLightingTargets; // half_lighting.hpp

// G1442 : effet qui ne fait que transformer la couleur de chaque pixel, sans lire ses voisins. L'effet d'avant peut l'appliquer dans sa
// propre passe (`RenderFeature::pixelStage`) ; plusieurs étapes se suivent dans l'ordre de cette énumération, une de chaque au plus.
enum class PixelStageKind : std::uint8_t
{
    kColorLut, // étalonnage : `texture` = LUT 3D, `params` = (taille - 1) / taille, 0,5 / taille, force
    kVignette  // vignettage : `params` = intensité, rayon, douceur, rondeur
};
struct PixelStage
{
    PixelStageKind kind = PixelStageKind::kColorLut;
    rhi::TextureHandle texture;
    std::array<float, 4> params{};
};

// Vue du graphe de l'image donnée aux plugins : le graphe lui-même et les ressources connues du renderer.
class RenderGraphBuilder
{
  public:
    struct Resources
    {
        RgTexture sceneColor;                    // couleur de la scène (résolution de rendu)
        RgTexture sceneDepth;                    // profondeur de la scène (invalide si absente)
        RgTexture motionVectors;                 // vecteurs de mouvement (invalide s'ils ne sont pas activés)
        RgTexture output;                        // destination de l'image (résolution de sortie)
        std::array<RgTexture, kAovCount> aovs{}; // AOV de la passe de scène (REN-21) ; invalides s'ils ne sont pas actifs
        rhi::Extent2D renderSize{};
        rhi::Extent2D outputSize{};
        rhi::Format sceneFormat =
            rhi::Format::kUndefined; // format de la couleur de scène (kUndefined : inconnu, graphe sans SceneRenderer)
    };

    // `frameBindings` : liaisons que les plugins ajoutent au groupe 0 de l'image (nul : `addFrameBinding` est refusé).
    RenderGraphBuilder(RenderGraph &graph, const Resources &resources, const rhi::Capabilities &capabilities, std::string scenePass,
                       std::vector<rhi::BindGroupEntry> *frameBindings = nullptr)
        : graph_(graph), resources_(resources), capabilities_(capabilities), scenePass_(std::move(scenePass)),
          frameBindings_(frameBindings), primaryScene_(resources.sceneColor)
    {
    }

    RenderGraph &graph() noexcept { return graph_; }
    const Resources &resources() const noexcept { return resources_; }
    const rhi::Capabilities &capabilities() const noexcept { return capabilities_; }

    // Texture d'un AOV (invalide si personne ne l'a demandé : voir `RenderFeature::requiredAovs`).
    RgTexture aov(Aov which) const noexcept { return resources_.aovs[static_cast<std::size_t>(which)]; }

    // La passe de scène lit `texture` : la passe qui l'écrit s'exécute avant la scène et n'est pas écartée (ex. carte d'ombre,
    // REN-06 ; la texture est ensuite liée au groupe 1 des matériaux qui la lisent).
    void addSceneInput(RgTexture texture)
    {
        if (auto scene = graph_.pass(scenePass_))
        {
            scene->readFinal(texture); // déclarée avant les plugins : sans readFinal, elle lirait le contenu d'avant l'image
        }
    }
    // Même chose pour un tampon (ex. les clusters de lumières du forward+, REN-04, lus par les matériaux).
    void addSceneInput(RgBuffer buffer)
    {
        if (auto scene = graph_.pass(scenePass_))
        {
            scene->readFinal(buffer);
        }
    }

    // Ajoute une liaison au groupe 0 de l'image (caméra 0, lumières 1, FrameData 2 sont au renderer ; liaisons
    // kFirstFeatureFrameBinding à rhi::kBindingsPerGroup - 1, soit 15 depuis M10 L6 : plugins). Liée à la passe de scène et à toute passe
    // qui utilise `ctx.frame()->group`, pour cette image. Refusée (kInvalidArgument) hors de [kFirstFeatureFrameBinding,
    // rhi::kBindingsPerGroup), déjà prise, ou sans renderer qui l'accepte. Exemple : les tampons de clusters du forward+ (liaisons 3 et 4).
    static constexpr std::uint32_t kFirstFeatureFrameBinding = 3;
    core::Result<> addFrameBinding(const rhi::BindGroupEntry &entry)
    {
        if (frameBindings_ == nullptr)
        {
            return core::makeError(core::ErrorCode::kInvalidArgument, "addFrameBinding: this renderer does not take frame bindings");
        }
        if (entry.binding < kFirstFeatureFrameBinding || entry.binding >= rhi::kBindingsPerGroup)
        {
            return core::makeError(core::ErrorCode::kInvalidArgument,
                                   "addFrameBinding: binding " + std::to_string(entry.binding) + " is reserved or out of range");
        }
        for (const rhi::BindGroupEntry &existing : *frameBindings_)
        {
            if (existing.binding == entry.binding)
            {
                return core::makeError(core::ErrorCode::kInvalidArgument,
                                       "addFrameBinding: binding " + std::to_string(entry.binding) + " is already taken");
            }
        }
        frameBindings_->push_back(entry);
        return {};
    }

    // M10 L3 : vrai si un plugin déclaré avant celui-ci a ajouté la liaison `binding` au groupe 0 de l'image (`addFrameBinding`,
    // ex. l'IBL en 5 à 7) : un effet qui lie `ctx.frame()->group` choisit ainsi la variante de shader qui la lit.
    bool hasFrameBinding(std::uint32_t binding) const noexcept
    {
        if (frameBindings_ == nullptr)
        {
            return false;
        }
        for (const rhi::BindGroupEntry &existing : *frameBindings_)
        {
            if (existing.binding == binding)
            {
                return true;
            }
        }
        return false;
    }

    // G1341 : un effet qui remplace toute la scène la lit dans `resources().sceneColor`, écrit son résultat dans `nextSceneColor`,
    // puis appelle `replaceSceneColor` : les plugins suivants et le renderer lisent cette texture, sans recopie. Invalide si le
    // renderer n'en a pas de ce format (la scène n'est pas en `format`, elle est dessinée droit dans la sortie, graphe sans
    // SceneRenderer) : l'effet écrit alors dans une texture à lui et la recopie dans la scène.
    using NextSceneColor = std::function<RgTexture(rhi::Format format)>;
    void provideNextSceneColor(NextSceneColor provider) { nextSceneProvider_ = std::move(provider); }
    RgTexture nextSceneColor(rhi::Format format)
    {
        if (resources_.sceneFormat != format)
        {
            return {};
        }
        if (resources_.sceneColor != primaryScene_)
        {
            return primaryScene_; // déjà lue par l'effet qui l'a remplacée
        }
        if (!alternateScene_.valid() && nextSceneProvider_)
        {
            alternateScene_ = nextSceneProvider_(format);
        }
        return alternateScene_;
    }
    bool isNextSceneColor(RgTexture texture) const noexcept { return texture.valid() && texture == spareSceneColor(); }
    void replaceSceneColor() noexcept
    {
        if (const RgTexture next = spareSceneColor(); next.valid())
        {
            resources_.sceneColor = next;
        }
    }
    // Vrai : la scène finie est dans la texture de rechange du renderer.
    bool sceneReplaced() const noexcept { return alternateScene_.valid() && resources_.sceneColor == alternateScene_; }

    // G1430 : un effet qui garde son résultat pour l'image suivante (historique du TAA) le donne tel quel comme couleur de scène,
    // `texture` étant à lui : ni copie, ni seconde écriture. Permis seulement quand ce qui suit ne fait que la lire, jusqu'à un effet
    // qui remplace la scène (`RenderFeature::sceneColorUse`) : le renderer le dit avant chaque plugin. `texture` a la taille de rendu et
    // le format `resources().sceneFormat`.
    void setSceneColorHandOffAllowed(bool allowed) noexcept { handOffAllowed_ = allowed; }
    bool sceneColorHandOffAllowed() const noexcept { return handOffAllowed_; }
    // Sans permission : ne fait rien et rend faux (un effet suivant écrirait dans la texture gardée) ; la passe doit alors écrire la scène.
    bool handOffSceneColor(RgTexture texture) noexcept
    {
        if (handOffAllowed_)
        {
            resources_.sceneColor = texture;
            handedOff_ = texture;
        }
        return handOffAllowed_;
    }
    // G1493 : vrai si la couleur de scène est une texture gardée par un effet précédent : un effet `SceneColorUse::kModifiesOrReplaces`
    // la remplace alors (`nextSceneColor`, toujours valide dans ce cas) au lieu d'écrire dedans.
    bool sceneColorHandedOff() const noexcept { return handedOff_.valid() && resources_.sceneColor == handedOff_; }

    // G1343 : image floue qu'un effet (bloom) laisse à ajouter à la scène par l'effet suivant (tonemapping), qui la lit de toute façon :
    // une passe plein écran de moins. Le renderer dit avant chaque plugin si celui qui le suit l'accepte
    // (`RenderFeature::acceptsSceneAddition`).
    struct SceneAddition
    {
        RgTexture texture;                       // couleur à ajouter, agrandie par le filtre tente 3×3 (post/bloom_tent.glsl)
        std::array<float, 4> params{0, 0, 1, 0}; // taille d'un texel de `texture` (x, y), rayon du filtre (texels), intensité
    };
    void setAdditionAccepted(bool accepted) noexcept { additionAccepted_ = accepted; }
    // Faux : l'effet suivant ne l'ajoutera pas, l'appelant le fait lui-même.
    bool deferSceneAddition(const SceneAddition &addition) noexcept
    {
        if (additionAccepted_)
        {
            addition_ = addition;
        }
        return additionAccepted_;
    }
    std::optional<SceneAddition> takeSceneAddition() noexcept { return std::exchange(addition_, std::nullopt); }

    // G1344 : passe qui écrit la scène finie dans la sortie, si le renderer l'a confiée à ce plugin
    // (`RenderFeature::canPresentScene`) : il y ajoute ses lectures (`readFinal` : elle est déclarée avant les effets) et ne déclare
    // pas la sienne ; `presentScene` y dessinera. nullopt : l'effet remplace la scène comme d'habitude.
    void setPresentPass(const RenderFeature *presenter, RenderGraph::PassBuilder pass)
    {
        presenter_ = presenter;
        presentPass_ = pass;
    }
    std::optional<RenderGraph::PassBuilder> presentPass(const RenderFeature &feature) const
    {
        return presenter_ == &feature ? presentPass_ : std::nullopt;
    }

    // G1491 : l'image finie est dans la sortie, au format `format` ; les plugins suivants la corrigent sur place : leur couleur de scène
    // est la sortie, sans couleur de rechange. Appelé par le renderer après le plugin qui l'a écrite (`RenderFeature::refinesOutput`).
    void continueOnOutput(rhi::Format format)
    {
        resources_.sceneColor = resources_.output;
        resources_.sceneFormat = format;
        primaryScene_ = resources_.output;
        alternateScene_ = {};
        nextSceneProvider_ = {};
    }

    // G1442 : effets qui suivent `host` et qu'il applique dans sa passe (`RenderFeature::takesPixelStages`), choisis par le renderer.
    void setPixelStages(const RenderFeature *host, std::span<RenderFeature *const> stages) noexcept
    {
        stageHost_ = host;
        stages_ = stages;
    }
    std::span<RenderFeature *const> pixelStages(const RenderFeature &host) const noexcept
    {
        return stageHost_ == &host ? stages_ : std::span<RenderFeature *const>{};
    }
    // Vrai : l'effet d'avant applique déjà `feature`, qui ne déclare donc rien.
    bool pixelStageTaken(const RenderFeature &feature) const noexcept { return std::ranges::find(stages_, &feature) != stages_.end(); }

    // Écrire APRÈS la mise à l'échelle (interface, superpositions) : une passe déclarée ici qui écrit `resources().output` suit
    // l'écriture de la mise à l'échelle (écrivains dans l'ordre de déclaration). Écrire AVANT (post-traitement de la scène) :
    // une passe qui écrit `resources().sceneColor` ; la mise à l'échelle la lit avec `readFinal`, donc après elle.

  private:
    // Celle des deux couleurs du renderer que la scène n'occupe pas (invalide : la seconde n'a pas été demandée).
    RgTexture spareSceneColor() const noexcept { return resources_.sceneColor != primaryScene_ ? primaryScene_ : alternateScene_; }

    RenderGraph &graph_;
    Resources resources_;
    const rhi::Capabilities &capabilities_;
    std::string scenePass_;
    std::vector<rhi::BindGroupEntry> *frameBindings_ = nullptr;
    NextSceneColor nextSceneProvider_; // G1341
    RgTexture primaryScene_;           // couleur de scène donnée par le renderer
    RgTexture alternateScene_;         // sa couleur de rechange
    bool handOffAllowed_ = false;      // G1430
    RgTexture handedOff_;              // couleur de scène donnée par un effet qui la garde
    bool additionAccepted_ = false;    // G1343
    std::optional<SceneAddition> addition_;
    const RenderFeature *presenter_ = nullptr; // G1344
    std::optional<RenderGraph::PassBuilder> presentPass_;
    const RenderFeature *stageHost_ = nullptr; // G1442
    std::span<RenderFeature *const> stages_;
};

// A61 C : mélange une valeur dans une signature de passes (`RenderFeature::passSignature`) ; même suite, même résultat.
constexpr std::uint64_t mixPassSignature(std::uint64_t seed, std::uint64_t value) noexcept
{
    std::uint64_t z = seed ^ (value + 0x9E3779B97F4A7C15ull + (seed << 6) + (seed >> 2));
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull; // finaliseur de splitmix64
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}
// Réglages en virgule flottante, par leurs bits.
constexpr std::uint64_t mixPassSignature(std::uint64_t seed, std::initializer_list<float> values) noexcept
{
    for (const float v : values)
    {
        seed = mixPassSignature(seed, std::uint64_t{std::bit_cast<std::uint32_t>(v)});
    }
    return seed;
}
template <typename Handle>
constexpr std::uint64_t mixPassSignature(std::uint64_t seed, Handle handle) noexcept
    requires requires {
        handle.index;
        handle.generation;
    }
{
    return mixPassSignature(mixPassSignature(seed, std::uint64_t{handle.index}), std::uint64_t{handle.generation});
}

// M10 L6b : résumé de ce que voient les captures d'un plugin (sondes de l'éclairage global) à cette image, calculé par le renderer
// quand un plugin demande la géométrie (`RenderFeature::wantsSceneGeometry`) et donné à `RenderFeature::observeScene`. Même valeur
// d'une image à l'autre tant que rien de capté ne change ; la caméra n'y entre pas (transformations en repère monde). Hachages
// mélangés par `mixPassSignature` : peu coûteux (une valeur par dessin et par lumière), sans invalidation fine.
struct SceneSignature
{
    std::uint64_t geometry = 0; // dessins opaques rejouables : tampons, transformation monde, matériau (groupe, paramètres PBR), lueur
    std::uint64_t lights = 0;   // lumières, ambiante, état de l'éclairage précalculé (LightManager de l'image)
    std::uint64_t lighting = 0; // révisions des plugins qui changent l'éclairage capté (`RenderFeature::lightingRevision` : IBL, ombres)
    friend bool operator==(const SceneSignature &, const SceneSignature &) noexcept = default;
};

// G1430 : ce que les passes d'un plugin font de `resources().sceneColor` à une image.
enum class SceneColorUse : std::uint8_t
{
    kNone,               // ni lue ni écrite
    kReads,              // lue seulement
    kReplaces,           // lue, puis remplacée : le résultat va dans `nextSceneColor` (ou la sortie), jamais dans la couleur lue
    kModifies,           // écrite sur place, en tout ou en partie
    kModifiesOrReplaces, // G1493 : comme kModifies, mais remplacée si elle est à un effet précédent (`sceneColorHandedOff`)
};

// G1450 : pré-passe de profondeur d'une image (`RenderFeature::observePrepass`).
struct PrepassContent
{
    bool halfLighting =
        false;             // l'éclairage à demi-résolution de l'image existe : `declareHalfLighting` est appelé (si le graphe est refait)
    bool complete = false; // tous les dessins opaques de la passe de scène y sont (aucun `drawCustom` sans second rappel)
};

class RenderFeature
{
  public:
    virtual ~RenderFeature() = default;
    virtual std::string name() const = 0;
    // Faux : le plugin est refusé à l'enregistrement (capacité optionnelle absente, docs/03 §3 règle 4).
    virtual bool supports(const rhi::Capabilities &capabilities) const noexcept
    {
        (void)capabilities;
        return true;
    }
    // REN-21 : AOV que ce plugin lit. Ils sont ajoutés à la passe de scène (cibles supplémentaires) tant que le plugin est
    // enregistré ; sans plugin ni demande, aucune cible de plus n'existe.
    virtual AovSet requiredAovs() const { return {}; }
    // G1411 : vrai si ce plugin lit la profondeur de la scène (`resources().sceneDepth`) dans un shader : elle est créée échantillonnable
    // tant qu'il est enregistré, comme avec `SceneRenderer::setDepthAsTextureEnabled(true)`. Lu à `beginFrame` ; faux par défaut.
    virtual bool samplesSceneDepth() const noexcept { return false; }
    // REN-19 : vrai si ce plugin veut une caméra décalée d'un sous-pixel à chaque image (suite de Halton du renderer, en mode
    // `JitterMode::kAuto`), comme un mode de mise à l'échelle temporel. Lu à `beginFrame` ; faux par défaut (aucun décalage).
    virtual bool wantsJitter() const noexcept { return false; }
    // M10 L6 : vrai si ce plugin rejoue la géométrie de l'image dans ses propres vues (`FrameResources::geometry`, ex. les captures
    // des sondes d'éclairage global). Lu à `beginFrame` ; faux par défaut : le renderer ne garde rien de plus.
    virtual bool wantsSceneGeometry() const noexcept { return false; }
    // M10 L6b : compteur qui change quand ce plugin change l'éclairage que les captures d'un autre plugin voient (environnement et
    // intensités de l'IBL, réglages des ombres). 0 par défaut (aucun effet sur les captures).
    virtual std::uint64_t lightingRevision() const noexcept { return 0; }
    // M10 L6b : résumé de la scène captée à cette image (voir SceneSignature), donné avant `prepare` quand un plugin demande la
    // géométrie. Rien par défaut.
    virtual void observeScene(const SceneSignature &signature) noexcept { (void)signature; }
    // A75.3 : définitions de préprocesseur que ce plugin demande aux programmes de maillage (ex. OROSMO_FORWARD_PLUS). Réunies par
    // `SceneRenderer::shaderDefines()`, dans l'ordre d'enregistrement des plugins ; aucune par défaut.
    virtual std::vector<Define> shaderDefines() const { return {}; }
    // G1380 : vrai si les matériaux suivent la liste de lumières de leur cluster (OROSMO_FORWARD_PLUS dans `shaderDefines`) ; faux par
    // défaut.
    virtual bool usesLightClusters() const noexcept { return false; }
    // G1400 : vrai si ce plugin dessine des ombres en temps réel (ShadowFeature) ; faux par défaut.
    virtual bool drawsRealtimeShadows() const noexcept { return false; }
    // M10 L7c-6 : définitions de plus pour les programmes des seuls dessins qui portent une lightmap (`Mesh::setLightmap` et UV2 :
    // second flux de sommets, emplacement 11), ex. OROSMO_LIGHTMAP de `LightmapFeature`. Réunies par
    // `SceneRenderer::lightmapShaderDefines()` ; aucune par défaut : aucun dessin ne change de programme.
    virtual std::vector<Define> lightmapShaderDefines() const { return {}; }
    // A63 : vrai si ce plugin, à cette image, modifie ou échantillonne la couleur de scène après la passe de scène (effets de
    // post-traitement). La scène n'est alors pas dessinée droit dans la sortie : l'effet garde sa place avant la superposition
    // (interface) et la couleur qu'il lit reste échantillonnable. Faux par défaut.
    virtual bool postProcessesScene() const noexcept { return false; }
    // G1343 : vrai si cet effet, à cette image, ajoute à la scène ce que l'effet enregistré juste avant lui laisse
    // (`RenderGraphBuilder::takeSceneAddition`). Faux par défaut.
    virtual bool acceptsSceneAddition() const noexcept { return false; }
    // G1442 : vrai si cet effet, à cette image, applique dans sa passe les étapes par pixel des effets qui le suivent
    // (`RenderGraphBuilder::pixelStages`). Faux par défaut.
    virtual bool takesPixelStages() const noexcept { return false; }
    // Genre d'étape, si cet effet n'est à cette image qu'une étape par pixel ; nullopt par défaut. Quand un effet la prend, le renderer
    // n'attend plus aucune passe de celui-ci, et `givePixelStage` est appelée à la déclaration du graphe : ses réglages entrent
    // comme d'habitude dans `passSignature`.
    virtual std::optional<PixelStageKind> pixelStage() const noexcept { return std::nullopt; }
    virtual PixelStage givePixelStage() { return {}; }
    // G1344 : vrai si les passes de ce plugin, à cette image, n'écrivent ni ne lisent `resources().sceneColor`. Un plugin enregistré
    // après le dernier effet qui répond faux (défaut, prudent) garde l'effet et la copie « upscale » séparés.
    virtual bool leavesSceneColor() const noexcept { return false; }
    // G1430 : la même chose en détail. `additionAccepted` : l'effet suivant ajoutera à la scène ce que celui-ci lui laisse
    // (`RenderGraphBuilder::deferSceneAddition`). Une scène qui n'est que lue, puis remplacée, peut être l'historique d'un effet
    // précédent (TAA). Le défaut, prudent, le fait recopier.
    virtual SceneColorUse sceneColorUse(bool additionAccepted) const noexcept
    {
        (void)additionAccepted;
        return leavesSceneColor() ? SceneColorUse::kNone : SceneColorUse::kModifies;
    }
    // G1344 : vrai si cet effet sait écrire son résultat droit dans la sortie. Avec `SceneRenderer::setRenderIntoOutput`, quand il
    // est le dernier effet et que seule la copie 1:1 le sépare de la sortie, le renderer déclare pour lui une passe raster à son nom, à
    // la place de « upscale » (les superpositions passent après) ; `declarePasses` la complète (`RenderGraphBuilder::presentPass`) et
    // `presentScene` y dessine, au format de la sortie, dans la passe déjà ouverte.
    virtual bool canPresentScene() const noexcept { return false; }
    virtual core::Result<> presentScene(RenderPassContext &ctx, rhi::Format format)
    {
        (void)ctx;
        (void)format;
        return core::makeError(core::ErrorCode::kUnsupported, "RenderFeature::presentScene: " + name() + " does not present the scene");
    }
    // G1491 : vrai si cet effet, à cette image, sait corriger sur place une image déjà affichable (`resources().sceneColor` est alors la
    // sortie, en RGBA8 échantillonnable), en n'y écrivant que ce qu'il change. L'effet d'avant peut alors écrire lui-même la sortie
    // (`canPresentScene`), et la scène aller droit dans la sortie s'il n'y en a pas (`SceneRenderer::setRenderIntoOutput`). Faux par
    // défaut.
    virtual bool refinesOutput() const noexcept { return false; }
    // G1450 : ce que la pré-passe de profondeur de cette image donne aux plugins, avant `prepare`. Rien par défaut.
    virtual void observePrepass(const PrepassContent &content) noexcept { (void)content; }
    // Données de l'image (caméra, temps, lumière principale), avant `declarePasses`. Un plugin peut y lire ce qu'il prépare
    // côté CPU (culling, mises à jour de tampons).
    virtual core::Result<> prepare(const FrameData &frame)
    {
        (void)frame;
        return {};
    }
    // Ajoute ses passes et ses ressources au graphe de l'image.
    virtual core::Result<> declarePasses(RenderGraphBuilder &builder) = 0;
    // G1312 : tuiles de l'éclairage à demi-résolution que ce plugin remplit à cette image (masque de halfTileBit, half_lighting.hpp).
    // Lu à `beginFrame` et pour les définitions de shader ; 0 par défaut : rien de plus n'existe.
    virtual std::uint32_t halfLightingTiles() const noexcept { return 0; }
    // Passes qui remplissent ces tuiles : appelée après la déclaration de la pré-passe et du repère, avant celle de la scène, donc
    // avant `declarePasses` (les ressources du plugin n'y sont pas encore importées : `graph().pass(nom)->readFinal(…)` ensuite).
    virtual core::Result<> declareHalfLighting(RenderGraphBuilder &builder, const HalfLightingTargets &targets)
    {
        (void)builder;
        (void)targets;
        return {};
    }
    // A61 C : graphe de passes gardé d'une image à l'autre. Résumé de ce que `declarePasses` déclarerait à cette image (passes et
    // accès, ressources importées ET leurs ressources GPU, liaisons `addFrameBinding`), lu après `prepare`. Tant que chaque plugin
    // rend la même valeur qu'à l'image précédente (et que plugins, cibles et tailles du renderer ne changent pas), le renderer
    // garde le graphe : `declarePasses` n'est PAS rappelé, les passes déjà déclarées s'exécutent de nouveau. Leurs fonctions lisent
    // donc l'état de l'image au moment de l'exécution (membres du plugin, `ctx.texture`, `ctx.frame()`), jamais une valeur de
    // l'image de déclaration copiée dans la capture (sauf si elle entre dans la signature : réglages d'un effet), et `declarePasses` ne
    // fait aucun travail par image (envoi, création d'un groupe : dans `prepare` ou dans la passe). `std::nullopt` (défaut, plugins d'avant
    // M8) : pas de cache, le graphe entier est reconstruit à chaque image. Voir `mixPassSignature`.
    virtual std::optional<std::uint64_t> passSignature() const { return std::nullopt; }
    // G1490 : appelée à la place de `declarePasses` quand le graphe est gardé, pour un plugin qui importe des ressources à lui dont la
    // ressource GPU change d'une image à l'autre (historique en double tampon) : il les remet par `RenderGraph::setImportedTexture` et
    // `setImportedBuffer`, et prépare ce que ses passes liront à l'exécution. Rien par défaut.
    virtual core::Result<> refreshPasses(RenderGraph &graph)
    {
        (void)graph;
        return {};
    }
    // M10 bis L20 (A153 point 4) : « receveur de transparents » (transparent receiver ; la file « Transparent » d'Unity, la passe
    // « Translucency » d'Unreal). Vrai : le renderer peut confier à ce plugin, par `receiveTransparent`, un maillage mélangé qu'il ne
    // dessine pas lui-même dans la passe de scène : aujourd'hui, en `TransparencyMode::kWeightedBlended`, un maillage à matériau PBR
    // `kBlend` ou `kPremultiplied` de `SceneRenderer::drawMesh` (G1101). Le PREMIER plugin enregistré qui répond vrai le reçoit ;
    // aucun : le maillage reste dans la passe de scène (comportement d'avant). Faux par défaut. `TransparentFeature` en est un.
    virtual bool receivesTransparents() const noexcept { return false; }
    // Reçoit `mesh` (sa géométrie, son matériau, sa transformation copiée au dépôt) pour l'image ouverte de `scene`, à composer avec le
    // mode `mode`. Appelée seulement si `receivesTransparents()` est vrai ; par défaut, refusée (kUnsupported). Une erreur renvoyée
    // remonte telle quelle à `drawMesh` : ni autre plugin ni passe de scène en repli (G1225), le maillage n'est pas dessiné dans
    // cette image. Un receveur ne refuse donc un maillage que sur une vraie erreur, pas pour un budget plein.
    virtual core::Result<> receiveTransparent(SceneRenderer &scene, Mesh &mesh, BlendMode mode)
    {
        (void)scene;
        (void)mesh;
        (void)mode;
        return core::makeError(core::ErrorCode::kUnsupported,
                               "RenderFeature::receiveTransparent: " + name() + " receives no transparent mesh");
    }
    // Fin de chaque `SceneRenderer::endFrame`, réussi ou non (après l'exécution du graphe, ou après l'échec qui l'a empêchée) : le
    // plugin oublie ce qui ne valait que pour cette image (dépôts, placements), pour que rien ne survive à l'image. Rien par défaut.
    virtual void frameEnded() noexcept {}
};

} // namespace orosmo::renderer
