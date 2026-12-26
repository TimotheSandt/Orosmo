#include "orosmo/renderer/scene_renderer.hpp"

#include "orosmo/renderer/blend_mode.hpp"
#include "orosmo/renderer/image.hpp"
#include "orosmo/core/log.hpp"

#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <span>
#include <string>
#include <utility>
#include <cstring>
#include <limits>
#include <vector>

namespace orosmo::renderer
{

using core::ErrorCode;
using core::makeError;

namespace
{
float halton(std::uint32_t index, std::uint32_t base)
{
    float result = 0.0f;
    float denominator = 1.0f;
    while (index > 0)
    {
        denominator *= static_cast<float>(base);
        result += static_cast<float>(index % base) / denominator;
        index /= base;
    }
    return result;
}

glm::vec2 haltonJitter(std::uint32_t index, std::uint32_t sequenceLength, int renderWidth, int renderHeight)
{
    const std::uint32_t sampleIndex = (index % sequenceLength) + 1;
    return {(halton(sampleIndex, 2) - 0.5f) * 2.0f / static_cast<float>(renderWidth),
            (halton(sampleIndex, 3) - 0.5f) * 2.0f / static_cast<float>(renderHeight)};
}

// M10 L6b : résumé de ce que les captures voient d'un dessin (SceneSignature::geometry) : ce que lisent gi_capture.vert et
// gi_capture.frag, rien d'autre. Repère monde (Mesh::modelMatrix, pas la tranche du bloc, relative à la caméra en rendu relatif) ;
// ni les push constants du dessin (les captures poussent les leurs ; un programme qui y met une position relative à la caméra
// réveillerait les sondes à chaque mouvement), ni `lightmapScaleOffset` (non lu par les captures) : une caméra qui bouge ne
// change rien (revue revuo de la PR #94).
std::uint64_t mixFloats(std::uint64_t seed, std::span<const float> values) noexcept
{
    for (const float v : values)
    {
        seed = mixPassSignature(seed, std::uint64_t{std::bit_cast<std::uint32_t>(v)});
    }
    return seed;
}

std::uint64_t captureSignature(const Mesh &mesh, rhi::BindGroupHandle group) noexcept
{
    std::uint64_t s = mixPassSignature(0, mesh.vertexBuffer());
    s = mixPassSignature(s, static_cast<std::uint64_t>(mesh.vertexOffset())); // copies d'un personnage : même tampon (G1461)
    s = mixPassSignature(s, mesh.indexBuffer());
    s = mixPassSignature(s, std::uint64_t{mesh.indexCount()});
    s = mixPassSignature(s, group);
    s = mixPassSignature(s, static_cast<std::uint64_t>(mesh.frontFace()));
    const glm::mat4 world = mesh.modelMatrix();
    s = mixFloats(s, std::span<const float>(&world[0][0], 16));
    // Mot d'information du bloc du modèle (objet, réception des ombres, surface, lueur : `info`, lu par gi_capture.vert).
    const std::span<const std::byte> block = mesh.modelBlock();
    const std::size_t infoEnd = Mesh::kModelBlockInfoOffset + 16;
    for (std::size_t offset = Mesh::kModelBlockInfoOffset; offset < infoEnd && offset + 4 <= block.size(); offset += 4)
    {
        std::uint32_t word = 0;
        std::memcpy(&word, block.data() + offset, sizeof word);
        s = mixPassSignature(s, std::uint64_t{word});
    }
    if (const auto &material = mesh.material(); material != nullptr)
    {
        const PbrParams &p = material->params();
        const std::array<float, 12> values{p.baseColorFactor.r, p.baseColorFactor.g, p.baseColorFactor.b, p.baseColorFactor.a,
                                           p.emissive.r,        p.emissive.g,        p.emissive.b,        p.metallic,
                                           p.roughness,         p.normalScale,       p.occlusionStrength, p.alphaCutoff};
        s = mixFloats(s, values);
        s = mixPassSignature(s, material->group());
        s = mixPassSignature(s, std::uint64_t{material->features()});
    }
    return s;
}

// M10 L6b : lumières, ambiante et état de l'éclairage précalculé (SceneSignature::lights).
std::uint64_t lightsSignature(const LightManager &lights) noexcept
{
    const auto mixLight = [](std::uint64_t s, const Light &l)
    {
        s = mixPassSignature(s, static_cast<std::uint64_t>(l.type));
        const std::array<float, 20> values{l.position.x,  l.position.y, l.position.z, l.direction.x, l.direction.y,
                                           l.direction.z, l.color.r,    l.color.g,    l.color.b,     l.strength,
                                           l.outerCone,   l.innerCone,  l.a,          l.b,           l.axis.x,
                                           l.axis.y,      l.axis.z,     l.halfWidth,  l.halfHeight,  l.twoSided ? 1.0f : 0.0f};
        s = mixFloats(s, values);
        s = mixPassSignature(s, static_cast<std::uint64_t>(l.mobility));
        return mixPassSignature(s, static_cast<std::uint64_t>(l.shadowMode));
    };
    std::uint64_t s = mixLight(mixPassSignature(0, static_cast<std::uint64_t>(lights.bakedLighting())), lights.ambient());
    for (const Light &light : lights.lights())
    {
        s = mixLight(s, light);
    }
    return mixPassSignature(s, std::uint64_t{lights.lights().size()});
}
} // namespace

core::Result<std::unique_ptr<SceneRenderer>> SceneRenderer::create(rhi::Device &device, ShaderLibrary &library, PipelineCache &pipelines,
                                                                   const SceneRendererConfig &config)
{
    const std::uint32_t framesInFlight = config.framesInFlight == 0 ? std::max(device.framesInFlight(), 1u) : config.framesInFlight;
    if (framesInFlight < device.framesInFlight())
    {
        return makeError(ErrorCode::kInvalidArgument, "SceneRenderer::create: framesInFlight (" + std::to_string(framesInFlight) +
                                                          ") is below the device's (" + std::to_string(device.framesInFlight()) + ")");
    }
    std::unique_ptr<SceneRenderer> renderer(new SceneRenderer(device, library, pipelines));
    renderer->graphCaching_ = config.cacheRenderGraph;
    auto blit = FullscreenBlit::create(device, library, pipelines, config.shaderDirectory);
    if (!blit)
    {
        return std::unexpected(blit.error());
    }
    renderer->blit_ = std::move(*blit);
    auto program = library.loadGraphics(config.shaderDirectory / "mesh.vert", config.shaderDirectory / "mesh.frag");
    if (!program)
    {
        return std::unexpected(program.error());
    }
    renderer->meshProgram_ = *program;
    renderer->shaderDirectory_ = config.shaderDirectory;
    renderer->pbrShaders_ = std::make_unique<PbrShaderCache>(library, config.shaderDirectory);
    // Anneau des données par image : FrameData à 0 (FrameResources::buffer la lit là), la caméra et les tranches du modèle après,
    // chacune alignée pour un tampon uniforme (décalages dynamiques du groupe 2).
    const std::uint64_t alignment = std::max<std::uint64_t>(device.capabilities().minUniformAlignment, 1);
    // G1462 : les dessins regroupés lisent ces tranches en table, une ligne de 256 octets chacune (ModelData de mesh.vert) depuis le
    // début de l'anneau ; leurs lignes y sont aussi.
    constexpr std::uint64_t kModelRow = 256;
    renderer->ring_ =
        FrameRing(rhi::BufferUsage::kUniform | rhi::BufferUsage::kVertex | rhi::BufferUsage::kStorage, "scene.frame-ring", framesInFlight);
    renderer->cameraOffset_ = alignUp(sizeof(FrameData), alignment);
    renderer->modelBase_ = alignUp(renderer->cameraOffset_ + sizeof(CameraData), std::max(alignment, kModelRow));
    renderer->modelSliceStride_ = alignUp(Mesh::kModelBlockSize, std::max(alignment, kModelRow));
    renderer->mergeSupported_ = renderer->modelSliceStride_ == kModelRow && device.capabilities().maxStorageBufferBindings > 2 * 8;
    renderer->slotGroups_.resize(renderer->ring_.framesInFlight());
    renderer->frameResources_.data = &renderer->frameData_;
    renderer->graph_.setFrameResources(&renderer->frameResources_);
    auto lights = LightManager::create(device, 1);
    if (!lights)
    {
        return std::unexpected(lights.error());
    }
    renderer->defaultLights_ = std::move(*lights);
    if (auto r = renderer->defaultLights_.upload(); !r)
    {
        return std::unexpected(r.error());
    }
    renderer->registerUpscaleMode(std::make_unique<BilinearBlitUpscaleMode>());
    renderer->setActiveUpscaleMode("bilinear-blit");
    return renderer;
}

SceneRenderer::~SceneRenderer()
{
    if (frameGenMode_)
    {
        frameGenMode_->shutdown();
    }
    if (activeUpscaleMode_ != nullptr)
    {
        activeUpscaleMode_->shutdown();
    }
    graph_.reset(); // les passes retiennent des pointeurs vers ce renderer et ses plugins
    features_.clear();
    device_.destroy(transmissionColor_); // M10 bis L9 (destruction différée par le RHI)
    if (!transmissionSampler_.isNull())
    {
        device_.destroy(transmissionSampler_);
    }
    for (SlotGroups &groups : slotGroups_)
    {
        device_.destroy(groups.frame);
        device_.destroy(groups.model);
        device_.destroy(groups.table);
    }
}

core::Result<std::unique_ptr<SceneRenderer>> SceneRenderer::create(const RenderContext &context, SceneRendererConfig config)
{
    if (config.shaderDirectory.empty())
    {
        config.shaderDirectory = context.shaderDirectory();
    }
    return create(context.device(), context.library(), context.pipelines(), config);
}

std::vector<Define> SceneRenderer::shaderDefines() const
{
    std::vector<Define> defines;
    for (const std::unique_ptr<RenderFeature> &feature : features_)
    {
        const std::vector<Define> wanted = feature->shaderDefines();
        defines.insert(defines.end(), wanted.begin(), wanted.end());
    }
    if (!areaLightPrograms_ && !activeLights().hadAreaLight()) // G1420
    {
        defines.emplace_back(kNoAreaLightsDefine, "1");
    }
    const std::vector<Define> aov = aovShaderDefines();
    defines.insert(defines.end(), aov.begin(), aov.end());
    if (const std::uint32_t tiles = halfLightingTiles(); tiles != 0) // G1312 : nombre de tuiles de la texture
    {
        defines.emplace_back("OROSMO_HALF_LIGHTING", std::to_string(halfTileCount(tiles)));
        // G1450 : la texture est liée, même pour un programme qui renonce à l'éclairage à demi-résolution (verre, G1413 : il retire la
        // définition d'au-dessus).
        defines.emplace_back("OROSMO_HALF_BOUND", "1");
        if ((tiles & halfTileBit(kHalfAreaTile)) != 0) // G1380
        {
            defines.emplace_back("OROSMO_AREA_HALF", "1");
        }
        if ((tiles & halfTileBit(kHalfEdgeTiles)) != 0) // G1471
        {
            defines.emplace_back("OROSMO_AREA_EDGES", "1");
        }
        if (halfEdges_ == HalfLightingEdges::kFast)
        {
            defines.emplace_back("OROSMO_HALF_FAST_EDGES", "1");
        }
    }
    // REN-35 (M10 bis, G1043) : vues « cascades » et « clusters » : elles passent par des macros des programmes de maillage
    // ordinaires (mesh.frag), pas par un programme de remplacement. Inertes sans ombres (OROSMO_SHADOWS) ni forward+
    // (OROSMO_FORWARD_PLUS) : le shader garde ses gardes `#ifdef`, l'image est inchangée.
    if (debugView_ == DebugView::kCascades)
    {
        defines.emplace_back("OROSMO_CASCADE_DEBUG", "1");
    }
    else if (debugView_ == DebugView::kClusters)
    {
        defines.emplace_back("OROSMO_CLUSTER_DEBUG", "1");
    }
    return defines;
}

bool SceneRenderer::drawsRealtimeShadows() const noexcept
{
    return std::ranges::any_of(features_, [](const std::unique_ptr<RenderFeature> &feature) { return feature->drawsRealtimeShadows(); });
}

bool SceneRenderer::usesLightClusters() const noexcept
{
    return std::ranges::any_of(features_, [](const std::unique_ptr<RenderFeature> &feature) { return feature->usesLightClusters(); });
}

std::uint32_t SceneRenderer::featureHalfTiles() const noexcept
{
    std::uint32_t tiles = 0;
    for (const std::unique_ptr<RenderFeature> &feature : features_)
    {
        tiles |= feature->halfLightingTiles();
    }
    return tiles;
}

bool SceneRenderer::halfAreaPays() const noexcept
{
    const bool shared = featureHalfTiles() != 0;
    const double areas = std::max(shared ? halfAreaMinimum_.shared : halfAreaMinimum_.alone, 1u);
    const double locals = std::max(shared ? halfAreaMinimum_.localsShared : halfAreaMinimum_.localsAlone, 1u);
    // Part du seuil atteinte : les deux sortes de lumières s'additionnent (G1470). Déjà faite, la tuile reste jusqu'à un quart sous le
    // seuil : un nombre qui va et vient autour de lui ne change rien.
    const LightManager &lights = activeLights();
    const double share = lights.unshadowedAreaLightCount() / areas + lights.unshadowedLocalLightCount() / locals;
    const double wanted = usesLightClusters() ? 2.0 : 1.0;
    return share >= (halfAreaKept_ != 0 ? 0.75 * wanted : wanted);
}

bool SceneRenderer::wantsHalfAreaTile() const noexcept
{
    return halfAreaLights_ && !severalLights_ && (halfAreaKept_ != 0 || halfAreaPays());
}

bool SceneRenderer::halfAreaEdgesPay() const noexcept
{
    const std::uint64_t minimum = std::max(usesLightClusters() ? halfAreaMinimum_.edgesClustered : halfAreaMinimum_.edges, 1u);
    return activeLights().unshadowedAreaLightCount() >= (halfEdgesKept_ != 0 ? minimum - minimum / 4 : minimum);
}

bool SceneRenderer::wantsHalfAreaEdges() const noexcept { return halfEdgesKept_ != 0 || halfAreaEdgesPay(); }

std::uint32_t SceneRenderer::halfLightingTiles() const noexcept
{
    std::uint32_t tiles = featureHalfTiles();
    if (wantsHalfAreaTile())
    {
        tiles |= halfTileBit(kHalfAreaTile) | (wantsHalfAreaEdges() ? halfTileBit(kHalfEdgeTiles) : 0u);
    }
    if (tiles == 0 || !device_.capabilities().compute)
    {
        return 0;
    }
    // Les normales de la pré-passe prennent un attachement : s'il en manque, pas de demi-résolution (calcul entier, même image).
    AovSet aovs = requestedAovs();
    aovs.add(Aov::kNormals);
    return aovs.count() + 1 <= device_.capabilities().maxColorAttachments ? tiles : 0;
}

std::vector<Define> SceneRenderer::lightmapShaderDefines() const
{
    std::vector<Define> extra;
    for (const std::unique_ptr<RenderFeature> &feature : features_)
    {
        const std::vector<Define> wanted = feature->lightmapShaderDefines();
        extra.insert(extra.end(), wanted.begin(), wanted.end());
    }
    if (extra.empty())
    {
        return {}; // aucun plugin de lightmaps chargé : pas de variante
    }
    std::vector<Define> defines = shaderDefines();
    defines.insert(defines.end(), extra.begin(), extra.end());
    return defines;
}

std::uint64_t SceneRenderer::revision() const
{
    std::vector<Define> defines = shaderDefines();
    std::vector<Define> lightmapDefines = lightmapShaderDefines();
    if (revision_ == 0 || defines != lastDefines_ || lightmapDefines != lastLightmapDefines_)
    {
        lastDefines_ = std::move(defines);
        lastLightmapDefines_ = std::move(lightmapDefines);
        ++revision_;
    }
    return revision_;
}

core::Result<std::shared_ptr<ShaderProgram>> SceneRenderer::resolveProgram(const Mesh &mesh, bool &lightmapped)
{
    if (mesh.program() != nullptr)
    {
        // Programme imposé (ancien chemin) ; sa variante avec lightmap, si le maillage en donne une (M10 L7c-6).
        lightmapped = lightmapped && mesh.lightmapProgram() != nullptr;
        return lightmapped ? mesh.lightmapProgram() : mesh.program();
    }
    // Révision lue une fois par image (beginFrame) : tous les dessins de l'image ont les mêmes définitions.
    if (mesh.material() != nullptr)
    {
        const std::uint32_t features = mesh.material()->features();
        auto &programs = lightmapped ? pbrLightmapPrograms_ : pbrPrograms_;
        if (auto found = programs.find(features); found != programs.end())
        {
            return found->second;
        }
        auto program = pbrShaders_->program(features, lightmapped ? resolvedLightmapDefines_ : resolvedDefines_);
        if (!program)
        {
            return std::unexpected(program.error());
        }
        programs.emplace(features, *program);
        return *program;
    }
    // Disposition kColored (MeshBuilder) : position, normale, couleur (trois vec3), sans instance : mesh.vert / mesh.frag.
    const std::vector<rhi::VertexAttribute> &attributes = mesh.vertexAttributes();
    const bool colored = !mesh.instanced() && attributes.size() == 3 &&
                         std::ranges::all_of(attributes, [](const rhi::VertexAttribute &a)
                                             { return a.binding == 0 && a.location < 3 && a.format == rhi::VertexFormat::kFloat3; });
    if (!colored)
    {
        return makeError(ErrorCode::kInvalidArgument,
                         "SceneRenderer::drawMesh: the mesh has no program, no material and not the default (colored) vertex layout");
    }
    std::shared_ptr<ShaderProgram> &resolved = lightmapped ? defaultLightmapProgram_ : defaultProgram_;
    const std::vector<Define> &defines = lightmapped ? resolvedLightmapDefines_ : resolvedDefines_;
    if (resolved == nullptr)
    {
        if (defines.empty())
        {
            resolved = meshProgram_;
        }
        else if (auto found = defaultPrograms_.find(defines); found != defaultPrograms_.end())
        {
            resolved = found->second;
        }
        else
        {
            auto program = library_.loadGraphics(shaderDirectory_ / "mesh.vert", shaderDirectory_ / "mesh.frag", defines);
            if (!program)
            {
                return std::unexpected(program.error());
            }
            defaultPrograms_.emplace(defines, *program); // gardé : les pipelines des images en vol le référencent
            resolved = *program;
        }
    }
    return resolved;
}

core::Result<RenderFeature *> SceneRenderer::addFeature(std::unique_ptr<RenderFeature> feature)
{
    if (feature == nullptr)
    {
        return makeError(ErrorCode::kInvalidArgument, "SceneRenderer::addFeature: null feature");
    }
    if (frameOpen_ || executing_)
    {
        // Revue PR #37 : les définitions des programmes sont figées à beginFrame ; un plugin ajouté ensuite (forward+) préparerait
        // des données que les dessins de l'image ne liraient pas.
        return makeError(ErrorCode::kBusy,
                         "SceneRenderer::addFeature: refused during a frame (between beginFrame and the end of endFrame)");
    }
    if (!feature->supports(device_.capabilities()))
    {
        return makeError(ErrorCode::kUnsupported, "SceneRenderer::addFeature: '" + feature->name() + "' is not supported by this device");
    }
    for (const auto &existing : features_)
    {
        if (existing->name() == feature->name())
        {
            return makeError(ErrorCode::kAlreadyExists,
                             "SceneRenderer::addFeature: a feature named '" + feature->name() + "' is registered");
        }
    }
    if (const std::uint32_t needed = (activeAovs() | feature->requiredAovs()).count() + 1;
        needed > device_.capabilities().maxColorAttachments)
    {
        return makeError(ErrorCode::kUnsupported, "SceneRenderer::addFeature: '" + feature->name() + "' needs " + std::to_string(needed) +
                                                      " color attachments, the device has " +
                                                      std::to_string(device_.capabilities().maxColorAttachments));
    }
    RenderFeature *const added = feature.get();
    const auto last = feature->staysAfterOthers() ? features_.end()
                                                  : std::ranges::find_if(features_, [](const auto &f) { return f->staysAfterOthers(); });
    features_.insert(last, std::move(feature));
    ++pluginsRevision_; // A61 C : nouveau plugin, graphe reconstruit
    return added;
}

void SceneRenderer::removeFeature(const std::string &name)
{
    if (frameOpen_ || executing_)
    {
        // Image en cours : les définitions des programmes (figées à beginFrame) et les liaisons du groupe 0 (déclarées à endFrame)
        // doivent rester celles des mêmes plugins ; le retrait est appliqué à la fin de l'image (EndOfFrame).
        pendingRemovals_.push_back(name);
        return;
    }
    if (std::erase_if(features_, [&](const std::unique_ptr<RenderFeature> &f) { return f->name() == name; }) > 0)
    {
        ++pluginsRevision_;
        graphValid_ = false;
        graph_.reset(); // les passes du plugin retiré pointent vers lui
        graphFrameBindings_.clear();
    }
    featureFrameBindings_.clear(); // les liaisons d'un plugin retiré ne doivent plus entrer dans le groupe 0 (redéclarées à chaque image)
}

RenderFeature *SceneRenderer::findFeature(std::string_view name) const noexcept
{
    const auto found = std::ranges::find_if(features_, [&](const auto &feature) { return feature->name() == name; });
    return found == features_.end() ? nullptr : found->get();
}

std::vector<std::string> SceneRenderer::featureNames() const
{
    std::vector<std::string> names;
    for (const auto &f : features_)
    {
        names.push_back(f->name());
    }
    return names;
}

void SceneRenderer::setOutputResolution(int width, int height) noexcept
{
    outputWidth_ = width;
    outputHeight_ = height;
}

void SceneRenderer::setRenderScale(float scale) noexcept
{
    if (scale <= 0.0f || scale > 1.0f)
    {
        return;
    }
    renderScale_ = scale;
    upscalingEnabled_ = scale < 1.0f;
}

core::Result<> SceneRenderer::setSceneColorFormat(rhi::Format format)
{
    if (format != rhi::Format::kRGBA8Unorm && format != rhi::Format::kRGBA16Float && format != rhi::Format::kRGBA32Float)
    {
        return makeError(ErrorCode::kInvalidArgument,
                         std::string("SceneRenderer::setSceneColorFormat: unsupported format ") + rhi::toString(format));
    }
    sceneColorFormat_ = format;
    return {};
}

void SceneRenderer::setJitterSequenceLength(std::uint32_t length) noexcept
{
    jitterSequenceLength_ = length > 0 ? length : 1;
    jitterIndex_ = jitterIndex_ % jitterSequenceLength_;
}

void SceneRenderer::registerUpscaleMode(std::unique_ptr<IUpscaleMode> mode)
{
    if (mode != nullptr)
    {
        upscaleModes_.push_back(std::move(mode));
    }
}

bool SceneRenderer::setActiveUpscaleMode(const std::string &name)
{
    IUpscaleMode *candidate = nullptr;
    if (name != "disabled")
    {
        for (auto &mode : upscaleModes_)
        {
            // Premier mode de ce nom qui est supporté (deux modes peuvent porter le même nom, pour des capacités différentes).
            if (mode && mode->name() == name && mode->supports(device_.capabilities()))
            {
                candidate = mode.get();
                break;
            }
        }
        // Inconnu, non supporté ou qui ne s'initialise pas : refusé, le mode actif reste en place.
        if (candidate == nullptr)
        {
            return false;
        }
        if (candidate == activeUpscaleMode_)
        {
            return true;
        }
        if (!candidate->initialize(device_))
        {
            return false;
        }
    }
    if (activeUpscaleMode_ != nullptr && activeUpscaleMode_ != candidate)
    {
        activeUpscaleMode_->shutdown();
    }
    activeUpscaleMode_ = candidate;
    advancedRan_ = false; // le nouveau mode part d'un historique vide
    return true;
}

std::string SceneRenderer::activeUpscaleMode() const
{
    return activeUpscaleMode_ == nullptr ? std::string("disabled") : activeUpscaleMode_->name();
}

std::vector<std::string> SceneRenderer::registeredUpscaleModes() const
{
    std::vector<std::string> names;
    for (const auto &mode : upscaleModes_)
    {
        if (mode)
        {
            names.push_back(mode->name());
        }
    }
    return names;
}

UpscaleRequirements SceneRenderer::activeUpscaleModeRequirements() const noexcept
{
    return activeUpscaleMode_ != nullptr ? activeUpscaleMode_->requirements() : UpscaleRequirements{};
}

void SceneRenderer::addPostProcessPass(std::unique_ptr<IPostProcessPass> pass)
{
    if (pass)
    {
        postProcessPasses_.push_back(std::move(pass));
        ++pluginsRevision_;
    }
}

void SceneRenderer::removePostProcessPass(const std::string &name)
{
    if (executing_)
    {
        // Demandé par une passe du graphe en cours (revue PR #37) : détruire le post-traitement (ou le graphe) détruirait la passe
        // qui s'exécute ; retrait appliqué à la fin de l'image (EndOfFrame).
        pendingPostRemovals_.push_back(name);
        return;
    }
    if (std::erase_if(postProcessPasses_, [&](const std::unique_ptr<IPostProcessPass> &p) { return p && p->name() == name; }) > 0)
    {
        ++pluginsRevision_;
        graphValid_ = false;
        graph_.reset(); // les passes du post-traitement retiré pointent vers lui
    }
}

core::Result<> SceneRenderer::setFrameGenerationMode(std::unique_ptr<IFrameGenerationMode> mode)
{
    // Le candidat est vérifié et initialisé AVANT d'arrêter le mode actif : un refus ne laisse pas le renderer sans mode.
    if (mode != nullptr)
    {
        if (!mode->isSupported(device_.capabilities()))
        {
            return makeError(ErrorCode::kUnsupported,
                             "setFrameGenerationMode: '" + mode->description().name + "' is not supported by this device");
        }
        if (!mode->initialize(device_))
        {
            return makeError(ErrorCode::kUnsupported, "setFrameGenerationMode: '" + mode->description().name + "' failed to initialize");
        }
    }
    if (frameGenMode_)
    {
        frameGenMode_->shutdown();
    }
    frameGenMode_ = std::move(mode);
    ++pluginsRevision_; // A61 C : la passe « frame-generation » apparaît ou disparaît
    generatedFrame_ = {};
    return {};
}

bool SceneRenderer::needsJitter() const noexcept
{
    return (modeRuns() && activeUpscaleMode_->requirements().needsJitter) ||
           std::any_of(features_.begin(), features_.end(), [](const auto &feature) { return feature->wantsJitter(); }); // REN-19 : TAA
}

bool SceneRenderer::needsHistory() const noexcept
{
    return (modeRuns() && activeUpscaleMode_->requirements().needsHistory) ||
           (frameGenMode_ != nullptr && frameGenMode_->description().needsHistory);
}

core::Result<> SceneRenderer::rebuildFrameGroup(LightManager &lights, bool featuresDeclared)
{
    // Un groupe 0 par zone de l'anneau (son tampon change d'une zone à l'autre), refait seulement si une de ses liaisons change.
    // Avant la déclaration des plugins (beginFrame), leurs liaisons ne sont pas encore connues : le groupe de la zone est gardé tel
    // quel (endFrame le refait si elles ont changé avant tout dessin).
    SlotGroups &slot = slotGroups_[ring_.slot()];
    const rhi::BufferHandle buffer = ring_.buffer();
    if (!slot.frame.isNull() && slot.buffer == buffer && slot.lights == lights.buffer().handle() &&
        (!featuresDeclared || slot.features == featureFrameBindings_))
    {
        frameGroup_ = slot.frame;
        frameResources_.group = frameGroup_;
        return {};
    }
    rhi::BindGroupDesc desc;
    desc.entries.push_back(
        {.binding = 0, .type = rhi::BindingType::kUniformBuffer, .buffer = buffer, .offset = cameraOffset_, .size = sizeof(CameraData)});
    desc.entries.push_back({.binding = 1, .type = rhi::BindingType::kStorageBuffer, .buffer = lights.buffer().handle()});
    desc.entries.push_back(
        {.binding = kFrameDataBinding, .type = rhi::BindingType::kUniformBuffer, .buffer = buffer, .offset = 0, .size = sizeof(FrameData)});
    desc.entries.insert(desc.entries.end(), featureFrameBindings_.begin(), featureFrameBindings_.end());
    desc.debugName = "scene.frame[" + std::to_string(ring_.slot()) + "]";
    auto group = device_.createBindGroup(desc);
    if (!group)
    {
        return std::unexpected(group.error());
    }
    device_.destroy(slot.frame); // destruction différée par le RHI : une image en vol a pu le lier
    slot.frame = *group;
    slot.buffer = buffer;
    slot.lights = lights.buffer().handle();
    slot.features = featureFrameBindings_;
    frameGroup_ = slot.frame;
    frameResources_.group = frameGroup_;
    return {};
}

core::Result<> SceneRenderer::beginFrame(rhi::CommandEncoder &encoder, const FrameOptions &options)
{
    if (frameOpen_)
    {
        return makeError(ErrorCode::kInvalidArgument, "SceneRenderer::beginFrame: the previous frame was not ended");
    }
    if (executing_)
    {
        // Appelé depuis un dessin ou une passe de l'image en cours d'exécution (endFrame) : vider les dessins invaliderait celui
        // qui s'exécute.
        return makeError(ErrorCode::kInvalidArgument,
                         "SceneRenderer::beginFrame: the previous frame is still executing (called from endFrame)");
    }
    if (outputWidth_ <= 0 || outputHeight_ <= 0)
    {
        return makeError(ErrorCode::kInvalidArgument, "SceneRenderer::beginFrame: set a non-empty output resolution first");
    }
    if (scaled())
    {
        frameWidth_ = std::max(1, static_cast<int>(static_cast<float>(outputWidth_) * renderScale_));
        frameHeight_ = std::max(1, static_cast<int>(static_cast<float>(outputHeight_) * renderScale_));
    }
    else
    {
        frameWidth_ = outputWidth_;
        frameHeight_ = outputHeight_;
    }
    // A147 : un mode temporel exécuté (TAAU) choisit la longueur de la suite selon l'échelle (plus de phases quand elle baisse).
    const std::uint32_t modeLength = modeRuns() ? activeUpscaleMode_->jitterSequenceLength(scaled() ? renderScale_ : 1.0f) : 0u;
    jitterLengthInUse_ = modeLength > 0 ? modeLength : jitterSequenceLength_;
    if (modeRuns() && activeUpscaleMode_->runsAtNativeScale() && !warnedDoubleTemporal_ &&
        std::any_of(features_.begin(), features_.end(), [](const auto &feature) { return feature->wantsJitter(); }))
    {
        warnedDoubleTemporal_ = true;
        LOG_WARNING("SceneRenderer: the temporal upscale mode '", activeUpscaleMode_->name(),
                    "' and a temporal plugin (TAA) both accumulate history; disable the TAA (AntiAliasing::select(kNone))");
    }
    if (jitterMode_ == JitterMode::kAuto)
    {
        if (needsJitter()) // seul un mode exécuté qui demande le jitter le reçoit
        {
            // L'indice est ramené dans la période courante : elle change avec l'échelle sous TAAU (32 à 0,5, 14 à 0,77).
            jitterIndex_ %= jitterLengthInUse_;
            currentJitter_ = haltonJitter(jitterIndex_, jitterLengthInUse_, frameWidth_, frameHeight_);
            jitterIndex_ = (jitterIndex_ + 1) % jitterLengthInUse_;
        }
        else
        {
            currentJitter_ = {0.0f, 0.0f};
            jitterIndex_ = 0;
        }
    }

    RenderTargetInfo info;
    info.size = {static_cast<std::uint32_t>(frameWidth_), static_cast<std::uint32_t>(frameHeight_)};
    // Avant les AOV : la tuile décide des normales, donc de la place des autres cibles, la même pour les définitions de shader (G1380).
    if (activeLights().hadAreaLight())
    {
        keepAreaLights(); // avant revision(), plus bas
    }
    severalLights_ = severalLights_ || std::exchange(halfEmptied_, false);
    halfAreaKept_ = !halfAreaLights_ || severalLights_ ? 0
                    : halfAreaPays()                   ? kHalfAreaKeptFrames
                                                       : halfAreaKept_ - std::min(halfAreaKept_, 1u);
    halfEdgesKept_ = halfAreaKept_ == 0 ? 0 : halfAreaEdgesPay() ? kHalfAreaKeptFrames : halfEdgesKept_ - std::min(halfEdgesKept_, 1u);
    aovActive_ = activeAovs();
    if (aovActive_.count() + 1 > device_.capabilities().maxColorAttachments)
    {
        return makeError(ErrorCode::kUnsupported, "SceneRenderer::beginFrame: " + std::to_string(aovActive_.count()) +
                                                      " auxiliary outputs need more color attachments than the device has");
    }
    aovLayout_ = AovLayout(aovActive_);
    info.colorFormats = aovLayout_.colorFormats(sceneColorFormat_); // sans AOV : la couleur seule, comme avant
    info.depth = true;
    halfTiles_ = halfLightingTiles();
    halfFeatures_.clear();
    for (const auto &feature : features_)
    {
        if (halfTiles_ != 0 && feature->halfLightingTiles() != 0)
        {
            halfFeatures_.push_back(feature.get());
        }
    }
    info.depthSampled = depthAsTextureEnabled_ || halfTiles_ != 0 ||
                        std::ranges::any_of(features_, [](const auto &feature) { return feature->samplesSceneDepth(); });
    info.debugName = "scene";
    if (!sceneTarget_.valid())
    {
        auto target = RenderTarget::create(device_, info);
        if (!target)
        {
            return std::unexpected(target.error());
        }
        sceneTarget_ = std::move(*target);
    }
    else
    {
        const RenderTargetInfo &now = sceneTarget_.info();
        if (now.colorFormats != info.colorFormats || now.depthSampled != info.depthSampled || now.size.width != info.size.width ||
            now.size.height != info.size.height)
        {
            if (auto r = sceneTarget_.reconfigure(info); !r)
            {
                return r;
            }
        }
    }
    // Zone de l'anneau de CETTE image (frameSerial_ après incrément) : son tampon existe avant les dessins (groupe 0 complet).
    ring_.beginFrame(frameSerial_ + 1);
    if (auto r = ring_.reserve(device_, modelBase_); !r)
    {
        return std::unexpected(r.error());
    }
    if (auto r = rebuildFrameGroup(activeLights(), false); !r)
    {
        return r;
    }
    frameOptions_ = options;
    prepassThisFrame_ = depthPrepass_ || halfTiles_ != 0;
    draws_.clear();
    recordMemos_.clear();
    pushBytes_.clear();
    geometry_.clear();
    geometrySignature_ = 0;
    geometryWanted_ = std::any_of(features_.begin(), features_.end(), [](const auto &feature) { return feature->wantsSceneGeometry(); });
    frameResources_.geometry = geometryWanted_ ? &geometry_ : nullptr;
    debugVertices_.clear();
    ringBytes_.assign(modelBase_, std::byte{0}); // en-tête (FrameData, caméra), rempli à endFrame
    encoder_ = &encoder;
    frameOpen_ = true;
    ++frameSerial_;
    // A75.3 : définitions des programmes résolus au dessin, une fois par image ; une nouvelle révision les fait recompiler.
    if (const std::uint64_t current = revision(); current != resolvedRevision_)
    {
        resolvedRevision_ = current;
        resolvedDefines_ = lastDefines_;
        resolvedLightmapDefines_ = lastLightmapDefines_;
        clearResolvedPrograms();
    }
    return {};
}

void SceneRenderer::clearResolvedPrograms() noexcept
{
    ++programGeneration_;
    pbrPrograms_.clear(); // les programmes restent dans pbrShaders_ (images en vol)
    pbrLightmapPrograms_.clear();
    defaultProgram_.reset();
    defaultLightmapProgram_.reset();
}

void SceneRenderer::setLights(LightManager *lights)
{
    lights_ = lights;
    if (activeLights().hadAreaLight())
    {
        keepAreaLights();
    }
}

void SceneRenderer::followAreaLights()
{
    if (!areaLightPrograms_ && activeLights().hadAreaLight()) // ajoutée depuis beginFrame
    {
        keepAreaLights();
    }
}

std::uint64_t SceneRenderer::programGeneration()
{
    followAreaLights();
    return programGeneration_;
}

void SceneRenderer::keepAreaLights()
{
    if (areaLightPrograms_)
    {
        return;
    }
    areaLightPrograms_ = true;
    if (frameOpen_) // les dessins qui suivent dans cette image les voient déjà ; les autres définitions restent celles de beginFrame
    {
        const auto dropped = [](const Define &define) { return define.first == kNoAreaLightsDefine; };
        std::erase_if(resolvedDefines_, dropped);
        std::erase_if(resolvedLightmapDefines_, dropped);
        clearResolvedPrograms();
    }
}

core::Result<> SceneRenderer::setCamera(Camera &camera)
{
    if (blit_ == nullptr)
    {
        return makeError(ErrorCode::kInvalidArgument, "SceneRenderer::setCamera: not created");
    }
    camera.setJitter(currentJitter_);
    cameraWireframe_ = camera.wireframe();
    cameraOrigin_ = cameraRelative_ ? camera.position() : glm::vec3(0.0f);
    // Données par image (REN-03) : mêmes matrices que le tampon de la caméra.
    cameraView_ = cameraRelative_ ? camera.relativeViewMatrix() : camera.viewMatrix();
    cameraProjection_ = camera.projectionMatrix();
    cameraWorld_ = glm::dvec3(camera.position());
    cameraData_ = camera.data(cameraRelative_); // envoyée avec les données de l'image (endFrame), dans sa zone de l'anneau
    return {};
}

core::Result<std::shared_ptr<ShaderProgram>> SceneRenderer::pbrProgram(std::uint32_t features, const std::vector<Define> &extraDefines)
{
    if (!frameOpen_)
    {
        return makeError(ErrorCode::kInvalidArgument, "SceneRenderer::pbrProgram: no frame is open");
    }
    followAreaLights();
    std::vector<Define> defines = resolvedDefines_;
    defines.insert(defines.end(), extraDefines.begin(), extraDefines.end());
    return pbrShaders_->program(features, defines);
}

core::Result<> SceneRenderer::ensureTransmissionColor(rhi::Extent2D size, rhi::Format format)
{
    if (transmissionSampler_.isNull())
    {
        rhi::SamplerDesc sd;
        sd.minFilter = rhi::Filter::kLinear;
        sd.magFilter = rhi::Filter::kLinear;
        sd.mipFilter = rhi::Filter::kLinear;
        sd.addressU = rhi::AddressMode::kClampToEdge;
        sd.addressV = rhi::AddressMode::kClampToEdge;
        sd.debugName = "scene.transmission";
        auto sampler = device_.createSampler(sd);
        if (!sampler)
        {
            return std::unexpected(sampler.error());
        }
        transmissionSampler_ = *sampler;
    }
    if (!transmissionColor_.isNull() && transmissionSize_.width == size.width && transmissionSize_.height == size.height &&
        transmissionFormat_ == format)
    {
        return {};
    }
    rhi::TextureDesc desc;
    desc.format = format;
    desc.size = {size.width, size.height, 1};
    desc.mipLevels = 0; // chaîne complète : flou selon la rugosité (niveau de mip)
    desc.usage = rhi::TextureUsage::kSampled | rhi::TextureUsage::kRenderTarget;
    desc.debugName = "scene.transmission";
    auto texture = device_.createTexture(desc);
    if (!texture)
    {
        return std::unexpected(texture.error());
    }
    device_.destroy(transmissionColor_); // destruction différée : une image en vol a pu la lire
    transmissionColor_ = *texture;
    transmissionSize_ = size;
    transmissionFormat_ = format;
    return {};
}

core::Result<> SceneRenderer::copyTransmissionColor(RenderPassContext &ctx, RgTexture sceneColor)
{
    transmissionRead_ = transmissionRead();
    if (transmissionRead_.levels > 0)
    {
        // G1340 : seulement les texels que les dessins transmissifs lisent. Niveau 0 au plus proche ; niveau 1 depuis la scène
        // elle-même (même contenu que le niveau 0) au filtre linéaire, comme `generateMips`. Le reste de la texture n'est pas écrit.
        const auto level = [&](std::uint32_t mip, const rhi::Rect &area, rhi::SamplerHandle sampler) -> core::Result<>
        {
            rhi::RenderPassDesc pass;
            pass.colors.push_back({.texture = transmissionColor_, .mipLevel = mip, .load = rhi::LoadOp::kDontCare});
            pass.debugName = "transmission.copy";
            ctx.encoder().beginRenderPass(pass);
            ctx.encoder().setScissor(area);
            auto r = blit_->draw(ctx.encoder(), ctx.texture(sceneColor), sampler, transmissionFormat_);
            ctx.encoder().endRenderPass();
            return r;
        };
        const rhi::Rect &area = transmissionRead_.area;
        if (auto r = level(0, area, blit_->nearestSampler()); !r || transmissionRead_.levels < 2)
        {
            return r;
        }
        const std::int32_t x = area.x / 2;
        const std::int32_t y = area.y / 2;
        const auto end = [](std::int32_t from, std::uint32_t extent, std::uint32_t size)
        { return std::min((from + static_cast<std::int32_t>(extent) + 1) / 2, static_cast<std::int32_t>(std::max(size / 2, 1u))); };
        const std::int32_t right = std::max(end(area.x, area.width, transmissionSize_.width), x + 1);
        const std::int32_t bottom = std::max(end(area.y, area.height, transmissionSize_.height), y + 1);
        return level(1, {x, y, static_cast<std::uint32_t>(right - x), static_cast<std::uint32_t>(bottom - y)}, blit_->linearSampler());
    }
    // Copie 1:1 (texels au centre : échantillonneur au plus proche), puis la chaîne de mips (filtre linéaire du backend).
    if (auto r = blit_->copy(ctx.encoder(), ctx.texture(sceneColor), blit_->nearestSampler(), transmissionColor_, transmissionFormat_,
                             "transmission.copy");
        !r)
    {
        return r;
    }
    ctx.encoder().generateMips(transmissionColor_);
    return {};
}

SceneRenderer::TransmissionRead SceneRenderer::transmissionRead() const
{
    // Le tri linéaire entre niveaux lit les niveaux floor(lod) et floor(lod) + 1, quatre texels de chacun : au niveau 1, jusqu'à deux
    // texels de lui de part et d'autre, soit quatre du niveau 0 ; le reste de la marge couvre le décalage des tailles impaires et le
    // sous-pixel de la caméra (jitter).
    constexpr std::int32_t kMargin = 8;
    const glm::mat4 viewProjection = glm::make_mat4(cameraData_.matrix);
    TransmissionRead read{.area = {}, .levels = 1};
    for (const SceneDraw &draw : draws_)
    {
        if (!draw.transmission || draw.culled)
        {
            continue;
        }
        if (draw.material == nullptr || !draw.transmissionBox.valid())
        {
            return {};
        }
        const PbrParams &params = draw.material->params();
        // Rugosité la plus forte du matériau (la carte ne fait que la réduire ; mesh_pbr.frag la borne à 0,03).
        const float roughness = std::clamp(params.roughness, 0.03f, 1.0f);
        const float lod = transmissionLod(roughness, params.ior, static_cast<float>(transmissionSize_.width));
        if (!(lod < 1.0f)) // verre dépoli : niveaux 2 et au-delà
        {
            return {};
        }
        if (lod > 0.0f)
        {
            read.levels = 2;
        }
        read.area = rectUnion(read.area, transmissionReadRect(draw.transmissionBox, params.thickness * draw.transmissionScale,
                                                              viewProjection, transmissionSize_, kMargin));
    }
    return read;
}

const SceneRenderer::RecordMemo *SceneRenderer::findMemo(const Mesh &mesh, const ShaderProgram &program) const
{
    constexpr std::size_t kRecent = 8; // les sortes de dessins d'un modèle ; au-delà, la recherche ordinaire
    const std::size_t count = std::min(recordMemos_.size(), kRecent);
    for (std::size_t i = 0; i < count; ++i)
    {
        const RecordMemo &memo = recordMemos_[recordMemos_.size() - 1 - i];
        if (memo.program == program.id() && memo.revision == program.revision() && memo.cull == mesh.cullMode() &&
            memo.frontFace == mesh.frontFace() && memo.material.blend == mesh.aovMaterial().blend &&
            memo.material.request == mesh.aovMaterial().request && sameVertexLayouts(memo.layouts, mesh))
        {
            return &memo;
        }
    }
    return nullptr;
}

core::Result<> SceneRenderer::recordPipelines(const Mesh &mesh, const std::shared_ptr<ShaderProgram> &meshProgram,
                                              const ShaderProgram &program, bool lines, bool lightmapStream, SceneDraw &draw)
{
    const ShaderProgram &drawProgram = *meshProgram;
    GraphicsState state;
    state.vertexBuffers = mesh.vertexBuffers();
    state.vertexAttributes = mesh.vertexAttributes();
    state.raster.cull = lines ? rhi::CullMode::kNone : mesh.cullMode();
    state.raster.frontFace = mesh.frontFace(); // miroir : sens horaire (dernier prepareTransform, celui de CE dessin)
    state.raster.fill = lines ? rhi::FillMode::kLine : rhi::FillMode::kFill;
    // Reverse-Z (REN-02) : le plus proche a la plus GRANDE profondeur. Le passage fil de fer redessine la même géométrie : à
    // profondeur égale, ses arêtes doivent passer.
    state.depth = {true, true, lines ? rhi::CompareOp::kGreaterEqual : rhi::CompareOp::kGreater};
    // Pré-passe (REN-04) : la scène retrouve la profondeur de la pré-passe (égale) sans la réécrire. Seuls les matériaux qui
    // écrivent la profondeur y sont (opaques, masqués : REN-41) ; un transparent n'y écrirait pas sa profondeur, il cacherait ce
    // qui est derrière lui. Il teste quand même la profondeur de la pré-passe, sans l'écrire.
    const bool prepass = prepassThisFrame_ && !lines && blendModeState(mesh.aovMaterial().blend).depthWrite;
    if (prepass)
    {
        state.depth = kAfterPrepassDepth;
    }
    state.depthFormat = rhi::Format::kD32Float;
    if (lightmapStream)
    {
        state.vertexBuffers.push_back(Mesh::lightmapUvLayout());
        state.vertexAttributes.push_back(Mesh::lightmapUvAttribute());
    }
    // REN-21 / REN-41 : un AOV n'est écrit que s'il est actif, si le matériau le veut (un transparent n'en écrit aucun par défaut) et
    // si le programme a la sortie ; le passage filaire n'en écrit jamais. Sans AOV, c'est la couleur seule, comme avant.
    aovColorTargets(state.colorTargets, aovLayout_, frameColorFormat(), lines ? AovSet{} : aovWrites(mesh.aovMaterial(), aovActive_),
                    program.reflection().colorOutputs);
    configureMaterialState(state, mesh.aovMaterial().blend, lines);
    state.debugName = program.name() + (lines ? ".lines" : "");
    auto pipeline = pipelines_.graphics(program, state);
    if (!pipeline)
    {
        return std::unexpected(pipeline.error());
    }
    draw.pipeline = *pipeline;
    if (prepass)
    {
        // Les normales pour l'éclairage à demi-résolution (G1312).
        GraphicsState depthOnly = depthPrepassState(state, prepassFlag(), aovLayout_.index(Aov::kNormals));
        depthOnly.debugName += ".prepass";
        auto prepassPipeline = pipelines_.graphics(drawProgram, depthOnly);
        if (!prepassPipeline)
        {
            return std::unexpected(prepassPipeline.error());
        }
        draw.prepassPipeline = *prepassPipeline;
    }
    if (mergeSupported_ && mergeDraws_ && !lines && &program == &drawProgram && debugView_ == DebugView::kNone && !mesh.instanced())
    {
        if (const BlendModeState blend = blendModeState(mesh.aovMaterial().blend); blend.depthWrite && !blend.readsSceneColor)
        {
            noteMergeSource(draw, meshProgram, state);
        }
    }
    return {};
}

core::Result<> SceneRenderer::record(Mesh &mesh, const std::shared_ptr<ShaderProgram> &meshProgram, bool lines, std::uint32_t modelOffset,
                                     bool lightmapped)
{
    const ShaderProgram &drawProgram = *meshProgram;
    // Mode de debug (REN-35) : un maillage texturé (uv à l'emplacement 2, groupe 1 de textures) prend la variante texturée.
    const bool textured = replacesMeshProgram() && !mesh.textureGroup().isNull() &&
                          std::ranges::any_of(mesh.vertexAttributes(), [](const rhi::VertexAttribute &a)
                                              { return a.location == 2 && a.binding == 0 && a.format == rhi::VertexFormat::kFloat2; });
    // M10 L7c-1 : vue des UV2, variante qui lit le second flux pour un maillage qui en a un.
    const bool lightmapView = debugView_ == DebugView::kLightmapUv && mesh.hasLightmapUvs() && debugViewLightmapProgram_;
    const ShaderProgram &program = !replacesMeshProgram() || !debugViewProgram_ ? drawProgram
                                   : lightmapView && textured                   ? *debugViewLightmapTexturedProgram_
                                   : lightmapView                               ? *debugViewLightmapProgram_
                                   : textured && debugViewTexturedProgram_      ? *debugViewTexturedProgram_
                                                                                : *debugViewProgram_;
    // Second flux des UV2 (liaison 2, emplacement 11) : seulement pour un programme qui le lit ; les autres dessins ne changent pas.
    // M10 L7c-6 : la variante avec lightmap du dessin (`lightmapped`) le lit aussi.
    const bool lightmapStream = mesh.hasLightmapUvs() && (readsLightmapUv(program) || (lightmapped && &program == &drawProgram));
    SceneDraw draw;
    std::uint32_t pushSize = 0;
    bool bounded = false;
    const bool plain = !lines && debugView_ == DebugView::kNone && !lightmapStream && !mesh.instanced();
    if (const RecordMemo *memo = plain ? findMemo(mesh, drawProgram) : nullptr; memo != nullptr)
    {
        draw.pipeline = memo->pipeline;
        draw.prepassPipeline = memo->prepassPipeline;
        draw.mergeable = memo->mergeable;
        pushSize = memo->pushSize;
        bounded = memo->keepsVertices;
    }
    else
    {
        if (auto r = recordPipelines(mesh, meshProgram, program, lines, lightmapStream, draw); !r)
        {
            return r;
        }
        // Taille de la révision qui a construit CE pipeline (après un rechargement qui ne se lie pas, c'est l'ancienne).
        pushSize = pipelines_.pushConstantSize(draw.pipeline);
        bounded = keepsVertices(drawProgram);
        if (plain)
        {
            recordMemos_.push_back({.program = drawProgram.id(),
                                    .revision = drawProgram.revision(),
                                    .cull = mesh.cullMode(),
                                    .frontFace = mesh.frontFace(),
                                    .material = mesh.aovMaterial(),
                                    .layouts = mesh.layouts(),
                                    .pipeline = draw.pipeline,
                                    .prepassPipeline = draw.prepassPipeline,
                                    .pushSize = pushSize,
                                    .mergeable = draw.mergeable,
                                    .keepsVertices = bounded});
        }
    }
    // Les valeurs sont celles de CE dessin : copiées maintenant.
    if (pushSize > 0)
    {
        draw.pushOffset = static_cast<std::uint32_t>(pushBytes_.size());
        draw.pushSize = pushSize;
        pushBytes_.resize(pushBytes_.size() + pushSize, std::byte{0});
        std::byte *constants = pushBytes_.data() + draw.pushOffset;
        if (const std::size_t n = std::min<std::size_t>(pushSize, mesh.pushConstants().size());
            n > 0) // memcpy(…, nullptr, 0) est un comportement indéfini
        {
            std::memcpy(constants, mesh.pushConstants().data(), n);
        }
        if (pushSize >= sizeof(std::int32_t))
        {
            const std::int32_t flag = lines ? 1 : 0; // convention mesh.frag : premier entier = fil de fer
            std::memcpy(constants, &flag, sizeof flag);
        }
    }
    draw.lights = &activeLights(); // les lumières choisies au moment du dessin, comme avant l'enregistrement différé
    // M10 bis L9 : un mode qui lit la scène (kTransmission) est joué après la copie de la scène opaque (passe « transmission »).
    draw.transmission = !lines && blendModeState(mesh.aovMaterial().blend).readsSceneColor;
    if (draw.transmission)
    {
        const glm::vec3 toCamera = mesh.position() - glm::vec3(cameraWorld_);
        draw.distance2 = glm::dot(toCamera, toCamera);
        if (&program == &drawProgram && mesh.program() == nullptr && mesh.material() != nullptr && !mesh.instanced() &&
            mesh.staticVertices() && mesh.localBounds().valid())
        {
            glm::mat4 model = mesh.modelMatrix(); // comme prepareTransform : relatif à l'origine de la caméra
            model[3] -= glm::vec4(cameraOrigin_, 0.0f);
            draw.transmissionBox = mesh.localBounds().transformed(model);
            draw.transmissionScale =
                std::max({glm::length(glm::vec3(model[0])), glm::length(glm::vec3(model[1])), glm::length(glm::vec3(model[2]))});
        }
    }
    draw.textureGroup = mesh.textureGroup();
    draw.material = mesh.material(); // revue PR #37 : un setMaterial avant endFrame ne détruit pas le groupe de CE dessin
    draw.modelOffset = modelOffset;
    draw.vertexBuffer = mesh.vertexBuffer();
    draw.instanceBuffer = mesh.instanced() ? mesh.instanceBuffer() : rhi::BufferHandle{};
    draw.lightmapUvBuffer = lightmapStream ? mesh.lightmapUvBuffer() : rhi::BufferHandle{};
    draw.indexBuffer = mesh.indexBuffer();
    draw.count = mesh.indexCount();
    draw.baseVertex = mesh.vertexOffset();
    if (lightmapStream && draw.baseVertex != 0)
    {
        // Le premier sommet décalerait aussi les UV2, dont le tampon n'a que ceux du maillage (personnage dans un tampon commun, G1461) :
        // c'est la liaison des sommets qui est décalée.
        draw.vertexOffset = static_cast<std::uint64_t>(draw.baseVertex) * mesh.vertexBuffers().front().stride;
        draw.baseVertex = 0;
    }
    draw.instanceCount = mesh.instanceCount();
    if (mesh.vertexBounds().valid() && draw.instanceBuffer.isNull()) // sinon : inconnue (sommets réécrits)
    {
        // Le modèle du bloc est celui que lisent les shaders (relatif à la caméra en rendu relatif), pour CE dessin.
        glm::mat4 model(1.0f);
        std::memcpy(&model, mesh.modelBlock().data(), sizeof model);
        draw.bounds = mesh.vertexBounds().around(model);
    }
    // M10 L6 : géométrie opaque gardée pour les plugins qui la rejouent (captures des sondes), avec ce que son groupe 1 contient.
    if (geometryWanted_ && !lines && draw.instanceBuffer.isNull() && blendModeState(mesh.aovMaterial().blend).depthWrite)
    {
        SceneGeometryDraw geometry;
        geometry.mesh = &mesh;
        geometry.modelOffset = modelOffset;
        geometry.materialGroup = draw.textureGroup;
        geometry.frontFace = mesh.frontFace();
        geometry.bounds = draw.bounds; // les programmes de la capture sont ceux du moteur
        if (!geometry.materialGroup.isNull())
        {
            for (const rhi::ReflectedBinding &b : drawProgram.reflection().bindings)
            {
                if (b.set != 1)
                {
                    continue;
                }
                geometry.albedoMap = geometry.albedoMap || (b.binding == 0 && b.type == rhi::BindingType::kSampledTexture);
                geometry.pbrMaterial = geometry.pbrMaterial || (b.binding == 5 && b.type == rhi::BindingType::kUniformBuffer);
                geometry.shadows = geometry.shadows || (b.binding == 6 && b.type == rhi::BindingType::kSampledTexture);
            }
        }
        geometry_.push_back(geometry);
        geometrySignature_ = mixPassSignature(geometrySignature_, captureSignature(mesh, draw.textureGroup));
    }
    if (!bounded)
    {
        draw.bounds = Aabb::empty();
    }
    draws_.push_back(std::move(draw));
    return {};
}

// Vertex shader du moteur : il pose les sommets par la matrice du modèle, sans les déplacer.
bool SceneRenderer::keepsVertices(const ShaderProgram &program) const
{
    const std::filesystem::path &file = program.vertexFile();
    return std::ranges::any_of(std::array{"mesh.vert", "mesh_textured.vert", "mesh_pbr.vert"},
                               [&](const char *name) { return file == shaderDirectory_ / name; });
}

void SceneRenderer::cullDraws()
{
    culledCount_ = 0;
    if (!frustumCulling_)
    {
        return;
    }
    // Matrice des vertex shaders de l'image, décalage du sous-pixel compris.
    const Frustum frustum = Frustum::fromMatrix(glm::make_mat4(cameraData_.matrix));
    for (SceneDraw &draw : draws_)
    {
        if (!draw.bounds.valid())
        {
            continue;
        }
        // Arrondi des positions calculées par le GPU.
        const glm::vec3 reach = glm::max(glm::abs(draw.bounds.min), glm::abs(draw.bounds.max));
        const glm::vec3 slack(1e-5f * std::max({reach.x, reach.y, reach.z}));
        draw.culled = frustum.outside({draw.bounds.min - slack, draw.bounds.max + slack});
        culledCount_ += draw.culled ? 1u : 0u;
    }
}

// Ancienne signature : comportement d'avant M8 (programme imposé obligatoire), fil de fer de la caméra donnée.
core::Result<> SceneRenderer::drawMesh(Mesh &mesh, const Camera &camera)
{
    return drawMeshWith(mesh, camera.wireframe() || wireframe_, false);
}

core::Result<> SceneRenderer::drawMesh(Mesh &mesh) { return drawMeshWith(mesh, cameraWireframe_ || wireframe_, true); }

core::Result<> SceneRenderer::drawMeshWith(Mesh &mesh, bool wireframe, bool resolve)
{
    if (!frameOpen_)
    {
        return makeError(ErrorCode::kInvalidArgument, "SceneRenderer::drawMesh: no frame is open");
    }
    if (!mesh.valid() || (!resolve && mesh.program() == nullptr))
    {
        return makeError(ErrorCode::kInvalidArgument, "SceneRenderer::drawMesh: the mesh is empty or has no graphics program");
    }
    followAreaLights();
    // M10 L7c-6 : variante avec lightmap, pour un dessin qui en porte une (page, UV2) quand un plugin de lightmaps est chargé. Un
    // mode de debug qui remplace le programme des maillages garde la variante ordinaire (pré-passe comprise).
    bool lightmapped = !resolvedLightmapDefines_.empty() && mesh.hasLightmap() && mesh.hasLightmapUvs() && !mesh.instanced() &&
                       !(replacesMeshProgram() && debugViewProgram_);
    auto program = resolveProgram(mesh, lightmapped);
    if (!program)
    {
        return std::unexpected(program.error());
    }
    if (*program == nullptr || (*program)->isCompute())
    {
        return makeError(ErrorCode::kInvalidArgument, "SceneRenderer::drawMesh: the mesh is empty or has no graphics program");
    }
    // M10 bis L9 (G1101) : en OIT pondéré, un matériau PBR mélangé est accumulé par le premier plugin « receveur de transparents »
    // enregistré (M10 bis L20, `RenderFeature::receivesTransparents` : `TransparentFeature`, avec ses dépôts, indépendamment de
    // l'ordre) au lieu d'être dessiné sans tri dans la passe de scène.
    if (transparencyMode_ == TransparencyMode::kWeightedBlended && !wireframe && mesh.material() != nullptr &&
        !(replacesMeshProgram() && debugViewProgram_))
    {
        const BlendMode blend = mesh.aovMaterial().blend;
        if (blend == BlendMode::kBlend || blend == BlendMode::kPremultiplied)
        {
            for (const auto &feature : features_)
            {
                if (feature->receivesTransparents())
                {
                    return feature->receiveTransparent(*this, mesh, blend);
                }
            }
        }
    }
    const TransformHistory history = motionHistory();
    // Bloc calculé côté CPU seulement : la tranche de l'image (anneau) le porte au GPU ; le tampon propre du maillage n'est plus
    // réécrit à chaque image (Mesh::uploadTransform le met à jour pour qui le lit lui-même).
    if (auto r = mesh.prepareTransform(cameraOrigin_, history); !r)
    {
        return r;
    }
    // Transformation de CE dessin, copiée maintenant : le maillage peut être redessiné ailleurs dans l'image (REN-01).
    auto slice = recordModelSlice(mesh);
    if (!slice)
    {
        return std::unexpected(slice.error());
    }
    if (auto r = record(mesh, *program, false, *slice, lightmapped); !r)
    {
        return r;
    }
    return wireframe || debugView_ == DebugView::kWireframe ? record(mesh, *program, true, *slice, lightmapped) : core::Result<>{};
}

core::Result<std::uint32_t> SceneRenderer::recordModelSlice(const Mesh &mesh)
{
    if (!frameOpen_)
    {
        return makeError(ErrorCode::kInvalidArgument, "SceneRenderer::recordModelSlice: no frame is open");
    }
    // Décalage dans la zone de l'anneau de l'image (après l'en-tête FrameData + caméra) : c'est directement le décalage dynamique
    // du groupe 2.
    const std::size_t offset = ringBytes_.size();
    if (offset + modelSliceStride_ > std::numeric_limits<std::uint32_t>::max())
    {
        return makeError(ErrorCode::kOutOfRange, "SceneRenderer::recordModelSlice: too many draws in one frame");
    }
    ringBytes_.resize(offset + modelSliceStride_, std::byte{0});
    const std::span<const std::byte> block = mesh.modelBlock();
    std::memcpy(ringBytes_.data() + offset, block.data(), block.size());
    return static_cast<std::uint32_t>(offset);
}

core::Result<> SceneRenderer::uploadFrameRing()
{
    // En-tête : FrameData (calculé par updateFrameData) et la dernière caméra donnée.
    std::memcpy(ringBytes_.data(), &frameData_, sizeof(FrameData));
    std::memcpy(ringBytes_.data() + cameraOffset_, &cameraData_, sizeof(CameraData));
    // Lignes de debug de l'image, à la suite (sommets : même tampon, usage kVertex).
    debugBase_ = alignUp(ringBytes_.size(), 256);
    if (!debugVertices_.empty())
    {
        const std::span<const std::byte> lines = std::as_bytes(std::span(debugVertices_));
        ringBytes_.resize(debugBase_ + lines.size(), std::byte{0});
        std::memcpy(ringBytes_.data() + debugBase_, lines.data(), lines.size());
    }
    if (auto r = ring_.reserve(device_, ringBytes_.size()); !r)
    {
        return std::unexpected(r.error());
    }
    // Groupe 2 (tranches du modèle) de la zone : refait seulement quand son tampon change (création, croissance).
    SlotGroups &slot = slotGroups_[ring_.slot()];
    if (slot.model.isNull() || slot.modelBuffer != ring_.buffer())
    {
        rhi::BindGroupDesc group;
        group.entries.push_back({.binding = 0,
                                 .type = rhi::BindingType::kUniformBuffer,
                                 .buffer = ring_.buffer(),
                                 .size = Mesh::kModelBlockSize,
                                 .dynamicOffset = true});
        group.debugName = "scene.model-slices[" + std::to_string(ring_.slot()) + "]";
        auto created = device_.createBindGroup(group);
        if (!created)
        {
            return std::unexpected(created.error());
        }
        device_.destroy(slot.model); // destruction différée par le RHI : une image en vol a pu le lier
        slot.model = *created;
        slot.modelBuffer = ring_.buffer();
    }
    modelSliceGroup_ = slot.model;
    const bool replayedFromTable = mergeSupported_ && mergeDraws_ && !geometry_.empty(); // G1481
    if ((!mergedDraws_.empty() || replayedFromTable) && (slot.table.isNull() || slot.tableBuffer != ring_.buffer()))
    {
        rhi::BindGroupDesc group;
        group.entries.push_back({.binding = 0, .type = rhi::BindingType::kStorageBuffer, .buffer = ring_.buffer()});
        group.debugName = "scene.model-table[" + std::to_string(ring_.slot()) + "]";
        auto created = device_.createBindGroup(group);
        if (!created)
        {
            return std::unexpected(created.error());
        }
        device_.destroy(slot.table);
        slot.table = *created;
        slot.tableBuffer = ring_.buffer();
    }
    modelTableGroup_ = slot.table;
    frameResources_.modelGroup = modelSliceGroup_;
    frameResources_.modelTable = replayedFromTable ? modelTableGroup_ : rhi::BindGroupHandle{};
    frameResources_.modelRowBytes = static_cast<std::uint32_t>(modelSliceStride_);
    frameResources_.buffer = ring_.buffer();
    // Une seule écriture pour toute l'image, dans une zone que plus aucune image en vol ne lit.
    return ring_.write(0, std::span<const std::byte>(ringBytes_));
}

core::Result<SceneDrawInfo> SceneRenderer::sceneDrawInfo()
{
    followAreaLights();
    return std::as_const(*this).sceneDrawInfo();
}

core::Result<SceneDrawInfo> SceneRenderer::sceneDrawInfo() const
{
    if (!frameOpen_)
    {
        return makeError(ErrorCode::kInvalidArgument, "SceneRenderer::sceneDrawInfo: no frame is open");
    }
    return SceneDrawInfo{sceneTarget_.info().colorFormats,
                         rhi::Format::kD32Float,
                         cameraOrigin_,
                         aovActive_,
                         resolvedDefines_,
                         motionHistory(),
                         debugView_,
                         prepassFlag()};
}

TransformHistory SceneRenderer::motionHistory() const noexcept
{
    // Vecteurs de mouvement : l'historique du modèle n'est suivi que si l'AOV existe (sinon l'envoi est celui d'avant).
    return aovActive_.has(Aov::kMotion) ? TransformHistory{frameIndex_ + 1, hasPreviousFrame_ ? previousCameraOrigin_ : cameraOrigin_}
                                        : TransformHistory{};
}

std::int32_t SceneRenderer::prepassFlag() const noexcept { return !prepassThisFrame_ ? 0 : halfTiles_ != 0 ? 3 : 2; }

GraphicsState depthPrepassState(GraphicsState state, std::int32_t prepassFlag, std::optional<std::uint32_t> normals)
{
    state.depth = {true, true, rhi::CompareOp::kGreater};
    for (std::size_t i = 0; i < state.colorTargets.size(); ++i)
    {
        if (prepassFlag != 3 || i != normals)
        {
            state.colorTargets[i].writeMask = rhi::ColorWriteMask::kNone;
        }
    }
    return state;
}

core::Result<> SceneRenderer::drawCustom(SceneDrawCallback draw, SceneDrawCallback prepass)
{
    if (!frameOpen_)
    {
        return makeError(ErrorCode::kInvalidArgument, "SceneRenderer::drawCustom: no frame is open");
    }
    if (!draw)
    {
        return makeError(ErrorCode::kInvalidArgument, "SceneRenderer::drawCustom: empty callback");
    }
    SceneDraw recorded;
    recorded.lights = &activeLights();
    recorded.custom = std::move(draw);
    recorded.customPrepass = std::move(prepass);
    draws_.push_back(std::move(recorded));
    return {};
}

core::Result<> SceneRenderer::drawDebug(const DebugDraw &debug)
{
    if (!debug.enabled() || debug.lineCount() == 0)
    {
        return {};
    }
    if (!frameOpen_)
    {
        return makeError(ErrorCode::kInvalidArgument, "SceneRenderer::drawDebug: no frame is open");
    }
    if (!debugProgram_)
    {
        auto program = library_.loadGraphics(shaderDirectory_ / "debug_line.vert", shaderDirectory_ / "debug_line.frag");
        if (!program)
        {
            return std::unexpected(program.error());
        }
        debugProgram_ = *program;
    }
    // Rendu relatif à la caméra : les positions sont ramenées à l'origine de la caméra avant l'envoi.
    std::vector<float> vertices = debug.vertices();
    if (cameraRelative_)
    {
        for (std::size_t v = 0; v < vertices.size(); v += DebugDraw::kFloatsPerVertex)
        {
            vertices[v] -= cameraOrigin_.x;
            vertices[v + 1] -= cameraOrigin_.y;
            vertices[v + 2] -= cameraOrigin_.z;
        }
    }
    GraphicsState state;
    state.topology = rhi::PrimitiveTopology::kLineList;
    // assign(1, ...) et non `= {{...}}` : GCC 13 en -O3 avec ASan signale à tort -Warray-bounds sur la liste d'un élément.
    state.vertexBuffers.assign(1, rhi::VertexBufferLayout{.binding = 0,
                                                          .stride = static_cast<std::uint32_t>(DebugDraw::kFloatsPerVertex * sizeof(float)),
                                                          .stepRate = rhi::VertexStepRate::kVertex});
    state.vertexAttributes = {{.location = 0, .binding = 0, .format = rhi::VertexFormat::kFloat3, .offset = 0},
                              {.location = 1, .binding = 0, .format = rhi::VertexFormat::kFloat4, .offset = 12}};
    state.raster.cull = rhi::CullMode::kNone;
    state.depth = {debug.depthTest(), false, rhi::CompareOp::kGreaterEqual}; // reverse-Z ; n'écrit pas la profondeur
    state.depthFormat = rhi::Format::kD32Float;
    aovColorTargets(state.colorTargets, aovLayout_, frameColorFormat(), AovSet{}, 1); // les lignes ne touchent que la couleur
    state.debugName = "debug.lines";
    auto pipeline = pipelines_.graphics(*debugProgram_, state);
    if (!pipeline)
    {
        return std::unexpected(pipeline.error());
    }
    // Les segments de toute l'image partagent un tampon, envoyé une fois à endFrame : chaque appel garde sa tranche.
    SceneDraw draw;
    draw.pipeline = *pipeline;
    draw.lights = &activeLights();
    draw.debugLines = true;
    draw.vertexOffset = debugVertices_.size() * sizeof(float);
    draw.count = static_cast<std::uint32_t>(vertices.size() / DebugDraw::kFloatsPerVertex);
    debugVertices_.insert(debugVertices_.end(), vertices.begin(), vertices.end());
    draws_.push_back(std::move(draw));
    return {};
}

void SceneRenderer::pushDrawConstants(rhi::CommandEncoder &e, const SceneDraw &draw, bool prepass) const
{
    const std::span<const std::byte> values = std::span(pushBytes_).subspan(draw.pushOffset, draw.pushSize);
    if (prepass && values.size() >= sizeof(std::int32_t))
    {
        // Convention mesh.frag : premier entier = 2 dans la pré-passe (couleur masquée, le shader saute son éclairage), 3 si elle
        // écrit aussi les normales (G1312).
        std::vector<std::byte> constants(values.begin(), values.end());
        const std::int32_t flag = prepassFlag();
        std::memcpy(constants.data(), &flag, sizeof flag);
        e.setPushConstants(constants);
    }
    else if (!values.empty())
    {
        e.setPushConstants(values);
    }
}

core::Result<> SceneRenderer::playDraws(rhi::CommandEncoder &e, bool prepass, bool transmission)
{
    // M10 bis L9 : la passe « transmission » joue les dessins transmissifs de l'arrière vers l'avant (égalité : ordre d'enregistrement).
    std::vector<std::uint32_t> order;
    if (transmission)
    {
        for (std::uint32_t i = 0; i < draws_.size(); ++i)
        {
            if (draws_[i].transmission)
            {
                order.push_back(i);
            }
        }
        std::ranges::stable_sort(order, [this](std::uint32_t a, std::uint32_t b) { return draws_[a].distance2 > draws_[b].distance2; });
    }
    const bool merged = !transmission && !plays_.empty(); // G1462
    const std::size_t count = transmission ? order.size() : merged ? plays_.size() : draws_.size();
    for (std::size_t k = 0; k < count; ++k)
    {
        const SceneDraw &draw = draws_[transmission ? order[k] : merged ? plays_[k].draw : k];
        if (draw.culled)
        {
            continue; // hors champ
        }
        if (prepass && draw.prepassPipeline.isNull() && !draw.customPrepass)
        {
            continue; // dessin externe, lignes, fil de fer : seulement dans la passe de scène
        }
        if (!prepass && !transmission && draw.transmission)
        {
            continue; // M10 bis L9 : joué par la passe « transmission »
        }
        // Les lumières ont pu changer pendant l'image (setLights après beginFrame) : le groupe suit avant chaque dessin.
        if (auto r = rebuildFrameGroup(*draw.lights, true); !r)
        {
            return r;
        }
        if (draw.custom)
        {
            if (auto r = (prepass ? draw.customPrepass : draw.custom)(e, frameGroup_); !r)
            {
                return r;
            }
            continue;
        }
        if (merged && plays_[k].merged >= 0)
        {
            playMerged(e, mergedDraws_[static_cast<std::size_t>(plays_[k].merged)], prepass);
            continue;
        }
        e.setPipeline(prepass ? draw.prepassPipeline : draw.pipeline);
        e.setBindGroup(0, frameGroup_);
        if (draw.debugLines)
        {
            e.setVertexBuffer(0, ring_.buffer(), debugBase_ + draw.vertexOffset);
            e.draw(draw.count);
            continue;
        }
        if (!draw.textureGroup.isNull())
        {
            e.setBindGroup(1, draw.textureGroup);
        }
        const std::uint32_t modelOffset = draw.modelOffset;
        e.setBindGroup(2, modelSliceGroup_, std::span(&modelOffset, 1)); // la tranche de CE dessin
        pushDrawConstants(e, draw, prepass);
        e.setVertexBuffer(0, draw.vertexBuffer, draw.vertexOffset);
        if (!draw.instanceBuffer.isNull())
        {
            e.setVertexBuffer(1, draw.instanceBuffer);
        }
        if (!draw.lightmapUvBuffer.isNull())
        {
            e.setVertexBuffer(Mesh::kLightmapUvBinding, draw.lightmapUvBuffer);
        }
        e.setIndexBuffer(draw.indexBuffer, rhi::IndexType::kUint32);
        e.drawIndexed(draw.count, draw.instanceCount, 0, draw.baseVertex);
    }
    return {};
}

core::Result<> SceneRenderer::updateFrameData()
{
    FrameData f;
    f.view = cameraView_;
    f.proj = cameraProjection_;
    f.viewProj = cameraProjection_ * cameraView_;
    f.invView = glm::inverse(f.view);
    f.invProj = glm::inverse(f.proj);
    f.invViewProj = glm::inverse(f.viewProj);
    f.prevViewProj = hasPreviousFrame_ ? previousViewProj_ : f.viewProj;
    const glm::vec3 shaderOrigin = cameraRelative_ ? glm::vec3(0.0f) : glm::vec3(cameraWorld_);
    f.cameraRelativeOrigin = glm::vec4(shaderOrigin, 0.0f);
    const SplitDouble x = splitDouble(cameraWorld_.x);
    const SplitDouble y = splitDouble(cameraWorld_.y);
    const SplitDouble z = splitDouble(cameraWorld_.z);
    f.cameraWorldHigh = {x.high, y.high, z.high, 0.0f};
    f.cameraWorldLow = {x.low, y.low, z.low, 0.0f};
    f.jitter = {currentJitter_.x, currentJitter_.y, hasPreviousFrame_ ? previousJitter_.x : currentJitter_.x,
                hasPreviousFrame_ ? previousJitter_.y : currentJitter_.y};
    const auto w = static_cast<float>(frameWidth_);
    const auto h = static_cast<float>(frameHeight_);
    f.viewport = {w, h, 1.0f / w, 1.0f / h};
    timeSeconds_ += static_cast<double>(deltaTime_);
    f.time = {static_cast<float>(timeSeconds_), deltaTime_, static_cast<float>(frameIndex_), frameNoiseSeed(frameIndex_)};
    // Lumière principale : la première lumière directionnelle des lumières actives.
    for (const Light &light : activeLights().lights())
    {
        if (light.type == LightType::kDirectional)
        {
            const float length = glm::length(light.direction);
            f.sunDirection = glm::vec4(length > 0.0f ? light.direction / length : light.direction, 1.0f);
            f.sunColor = glm::vec4(light.color * light.strength, 0.0f);
            break;
        }
    }
    f.planet = environment_.planet;
    f.scatteringRayleigh = environment_.scatteringRayleigh;
    f.scatteringMie = environment_.scatteringMie;
    f.exposure = {environment_.exposure, 0.0f, 0.0f, 0.0f};
    frameData_ = f;
    previousViewProj_ = f.viewProj;
    previousCameraOrigin_ = cameraOrigin_;
    previousJitter_ = currentJitter_;
    hasPreviousFrame_ = true;
    ++frameIndex_;
    return {}; // envoyé avec le reste de l'image par uploadFrameRing
}

core::Result<> SceneRenderer::ensureHistory(RenderTarget &target, bool &fresh)
{
    const std::uint32_t w = static_cast<std::uint32_t>(frameWidth_);
    const std::uint32_t h = static_cast<std::uint32_t>(frameHeight_);
    fresh = false;
    if (!target.valid())
    {
        RenderTargetInfo info;
        info.size = {w, h};
        info.colorFormats = {rhi::Format::kRGBA8Unorm};
        info.depth = false;
        info.debugName = "scene.history";
        auto created = RenderTarget::create(device_, info);
        if (!created)
        {
            return std::unexpected(created.error());
        }
        target = std::move(*created);
        fresh = true;
    }
    else if (target.width() != w || target.height() != h)
    {
        if (auto r = target.resize(w, h); !r)
        {
            return r;
        }
        fresh = true;
    }
    return {};
}

bool SceneRenderer::outputSampled(rhi::TextureHandle texture) const
{
    // A63 : un plugin peut échantillonner la couleur de scène ; quand c'est la sortie, elle doit l'accepter (revue CodeRabbit PR #12).
    const auto desc = device_.textureDesc(texture);
    return desc && rhi::hasFlag(desc->usage, rhi::TextureUsage::kSampled);
}

bool SceneRenderer::outputRefinable(const UpscaleTarget &output) const
{
    return output.format == rhi::Format::kRGBA8Unorm && outputSampled(output.texture);
}

void SceneRenderer::setRenderGraphCaching(bool enabled) noexcept
{
    graphCaching_ = enabled;
    graphValid_ = false; // la prochaine image reconstruit (et garde ou non) le graphe
}

void SceneRenderer::mergePixelStages()
{
    stageHost_ = nullptr;
    stages_.clear();
    const auto host = std::ranges::find_if(features_, [](const auto &f) { return f->takesPixelStages(); });
    if (host == features_.end())
    {
        return;
    }
    std::optional<PixelStageKind> last;
    for (auto it = std::next(host); it != features_.end(); ++it)
    {
        const std::optional<PixelStageKind> kind = (*it)->pixelStage();
        if (kind && (!last || *kind > *last))
        {
            stages_.push_back(it->get());
            last = kind;
        }
        else if (!(*it)->leavesSceneColor())
        {
            break; // ce plugin lit ou écrit la scène : ce qui le suit garde sa passe
        }
    }
    stageHost_ = stages_.empty() ? nullptr : host->get();
}

RenderFeature *SceneRenderer::scenePresenter(const UpscaleTarget &output) const
{
    // Mêmes conditions que le dessin droit dans la sortie (A63), sauf le format et les AOV : l'effet lit la cible de scène.
    if (!renderIntoOutput_ || output.texture.isNull() || scaled() || modeRuns() || needsHistory() || frameGenMode_ != nullptr ||
        !postProcessPasses_.empty() || output.size.width != static_cast<std::uint32_t>(frameWidth_) ||
        output.size.height != static_cast<std::uint32_t>(frameHeight_))
    {
        return nullptr;
    }
    // G1491 : l'effet qui corrige la sortie sur place laisse un effet d'avant l'écrire ; sans lui, il l'écrit lui-même.
    const bool refinable = outputRefinable(output);
    RenderFeature *presenter = nullptr;
    for (auto it = features_.rbegin(); it != features_.rend(); ++it)
    {
        if ((*it)->canPresentScene())
        {
            if (!refinable || !(*it)->refinesOutput())
            {
                return it->get();
            }
            presenter = presenter == nullptr ? it->get() : presenter;
        }
        else if (!(*it)->leavesSceneColor() && std::ranges::find(stages_, it->get()) == stages_.end())
        {
            break; // ce plugin écrit dans la scène (ou la lit) après l'effet
        }
        if (presenter != nullptr && !(*it)->leavesOutput())
        {
            break; // une superposition avant la correction : elle n'en fait pas partie
        }
    }
    return presenter;
}

core::Result<> SceneRenderer::buildGraph(const UpscaleTarget &output, bool hadHistory)
{
    graphReused_ = false;
    const rhi::Extent2D renderSize{static_cast<std::uint32_t>(frameWidth_), static_cast<std::uint32_t>(frameHeight_)};
    // A63 : la scène va droit dans la sortie quand la copie 1:1 serait la seule chose entre les deux (voir setRenderIntoOutput).
    // La couleur de scène et la sortie sont alors UNE ressource du graphe : l'ordre des passes qui écrivent la sortie est gardé.
    const bool intoOutput =
        renderIntoOutput_ && !output.texture.isNull() && !scaled() && !modeRuns() && !needsHistory() && frameGenMode_ == nullptr &&
        postProcessPasses_.empty() && aovLayout_.set().list().empty() && output.format == sceneTarget_.info().colorFormats[0] &&
        output.size.width == renderSize.width && output.size.height == renderSize.height &&
        std::ranges::none_of(features_, [](const auto &f) { return f->postProcessesScene(); }) && outputSampled(output.texture);
    mergePixelStages();
    presenter_ = intoOutput ? nullptr : scenePresenter(output);
    renderedIntoOutput_ = intoOutput || presenter_ != nullptr;

    // ── Historique en double tampon : lecture de l'image précédente, copie de l'image courante dans l'autre tampon ──────
    // L'historique n'est « l'image précédente » que s'il a été écrit avec succès à l'image précédente, à la même taille.
    // `hadHistory` est l'état lu par endFrame AVANT toute opération qui peut échouer ; historyValid_ est déjà faux : seule une copie
    // réussie suivie d'une exécution réussie du graphe le revalide (un échec le laisse invalide, de même qu'une image qui n'en a
    // pas besoin).
    const bool history = needsHistory();
    bool previousValid = false;
    const std::uint32_t next = hadHistory ? (lastHistory_ ^ 1u) : lastHistory_;
    if (history)
    {
        bool fresh = false;
        if (hadHistory)
        {
            RenderTarget &previous = history_[lastHistory_];
            previousValid = previous.valid() && previous.width() == renderSize.width && previous.height() == renderSize.height;
        }
        if (auto r = ensureHistory(history_[next], fresh); !r)
        {
            return r;
        }
    }
    // Lus par les passes du renderer à l'exécution (graphe gardé : rien n'est copié à la déclaration).
    passOutput_ = output;
    passResetHistory_ = resetHistoryNextFrame_ || !previousValid;
    passResetRequested_ = resetHistoryNextFrame_;
    passPreviousHistory_ = previousValid ? history_[lastHistory_].color(0) : rhi::TextureHandle{};
    passNextHistory_ = next;

    // ── M10 L6b : résumé de la scène captée, pour les plugins qui rejouent la géométrie (détection des changements) ─────────
    if (geometryWanted_)
    {
        SceneSignature signature;
        signature.geometry = mixPassSignature(geometrySignature_, std::uint64_t{geometry_.size()});
        signature.lights = lightsSignature(activeLights());
        for (std::size_t i = 0; i < features_.size(); ++i)
        {
            signature.lighting = mixPassSignature(mixPassSignature(signature.lighting, std::uint64_t{i}), features_[i]->lightingRevision());
        }
        for (const auto &feature : features_)
        {
            feature->observeScene(signature);
        }
    }

    // ── Plugins : préparation de l'image (toujours), avant de décider si le graphe resert ─────────────────────────────
    const PrepassContent prepassContent{
        .halfLighting = halfTiles_ != 0 && prepassThisFrame_ && !sceneTarget_.depth().isNull(),
        .complete = prepassThisFrame_ && std::ranges::none_of(draws_, [](const SceneDraw &d) { return d.custom && !d.customPrepass; })};
    for (const auto &feature : features_)
    {
        feature->observePrepass(prepassContent); // G1450
        if (auto r = feature->prepare(frameData_); !r)
        {
            return makeError(r.error().code, "feature '" + feature->name() + "': " + r.error().message, r.error().where);
        }
    }

    // ── A61 C : graphe gardé si rien de ce dont dépend sa structure n'a changé ───────────────────────────────────────
    GraphKey &key = frameKey_;
    key.plugins = pluginsRevision_;
    key.upscaleMode = activeUpscaleMode_;
    key.frameGeneration = frameGenMode_.get();
    key.outputFormat = output.format;
    key.outputSize = output.size;
    key.renderSize = renderSize;
    key.sceneFormat = sceneTarget_.info().colorFormats[0];
    key.aovs = aovLayout_.set();
    key.depth = !sceneTarget_.depth().isNull();
    key.intoOutput = intoOutput;
    key.presenter = presenter_;
    key.stages = stages_;
    key.prepass = prepassThisFrame_;
    key.clearDepth = frameOptions_.clearDepth;
    key.clearColor = frameOptions_.clearColor;
    key.debugView = debugView_;
    key.runsMode = modeRuns();
    key.scaledFrame = scaled();
    key.history = history;
    key.previousHistory = previousValid;
    // M10 bis L9 : passes de transmission seulement pour une image qui a un dessin transmissif.
    transmissionDraws_ =
        static_cast<std::uint32_t>(std::ranges::count_if(draws_, [](const SceneDraw &d) { return d.transmission && !d.culled; }));
    transmissionThisFrame_ = transmissionDraws_ > 0;
    key.transmission = transmissionThisFrame_;
    if (halfTiles_ != 0)
    {
        const HalfLighting::LightTile lights{.clustered = usesLightClusters(),
                                             .areaLights = areaLightPrograms_ || activeLights().hadAreaLight()};
        if (auto r = half_.ensure(device_, library_, shaderDirectory_, renderSize, halfTiles_, lights); !r)
        {
            return r;
        }
    }
    key.halfTiles = halfTiles_;
    key.halfTexture = halfTiles_ != 0 ? half_.texture() : rhi::TextureHandle{};
    key.handOffs.clear();
    for (std::size_t i = 0; i < features_.size(); ++i)
    {
        key.handOffs.push_back(sceneReplacedAfter(i));
    }
    key.signatures.clear();
    bool cacheable = graphCaching_;
    for (const auto &feature : features_)
    {
        key.signatures.push_back(feature->passSignature());
        cacheable = cacheable && key.signatures.back().has_value();
    }
    if (cacheable && graphValid_ && key == graphKey_)
    {
        if (auto r = refreshGraphImports(output); !r)
        {
            graphValid_ = false;
            return r;
        }
        for (const auto &feature : features_) // G1490
        {
            if (auto r = feature->refreshPasses(graph_); !r)
            {
                graphValid_ = false;
                return makeError(r.error().code, "feature '" + feature->name() + "': " + r.error().message, r.error().where);
            }
        }
        featureFrameBindings_ = graphFrameBindings_; // liaisons du groupe 0 déclarées avec le graphe
        graphReused_ = true;
        return {};
    }
    graphValid_ = false;
    if (auto r = declareGraph(output, intoOutput); !r)
    {
        return r;
    }
    ++graphBuilds_;
    std::swap(graphKey_, frameKey_);
    graphFrameBindings_ = featureFrameBindings_;
    graphValid_ = cacheable;
    return {};
}

core::Result<> SceneRenderer::refreshGraphImports(const UpscaleTarget &output)
{
    const GraphImports &in = graphImports_;
    const auto set = [this](RgTexture texture, rhi::TextureHandle handle) -> core::Result<>
    { return texture.valid() ? graph_.setImportedTexture(texture, handle) : core::Result<>{}; };
    if (auto r = set(in.output, output.texture); !r)
    {
        return r;
    }
    if (in.sceneColor.valid() && in.sceneColor != in.output)
    {
        if (auto r = set(in.sceneColor, sceneTarget_.color(0)); !r)
        {
            return r;
        }
    }
    if (in.nextScene.valid())
    {
        auto next = sceneTarget_.alternateColor();
        if (!next)
        {
            return std::unexpected(next.error());
        }
        if (auto r = set(in.nextScene, *next); !r)
        {
            return r;
        }
    }
    for (const Aov aov : aovLayout_.set().list()) // mêmes AOV qu'à la déclaration (dans la clé du graphe)
    {
        if (auto r = set(in.aovs[static_cast<std::size_t>(aov)], sceneTarget_.color(*aovLayout_.index(aov))); !r)
        {
            return r;
        }
    }
    if (auto r = set(in.sceneDepth, sceneTarget_.depth()); !r)
    {
        return r;
    }
    if (auto r = set(in.previousHistory, passPreviousHistory_); !r)
    {
        return r;
    }
    return in.nextHistory.valid() ? set(in.nextHistory, history_[passNextHistory_].color(0)) : core::Result<>{};
}

bool SceneRenderer::acceptsAdditionAfter(std::size_t feature) const noexcept
{
    return feature + 1 < features_.size() && features_[feature + 1]->acceptsSceneAddition();
}

bool SceneRenderer::sceneReplacedAfter(std::size_t feature) const noexcept
{
    for (std::size_t i = feature + 1; i < features_.size(); ++i)
    {
        if (std::ranges::find(stages_, features_[i].get()) != stages_.end())
        {
            continue; // appliqué par l'effet d'avant (G1442) : aucune passe
        }
        switch (features_[i]->sceneColorUse(acceptsAdditionAfter(i)))
        {
            case SceneColorUse::kNone:
            case SceneColorUse::kReads:
                break;
            case SceneColorUse::kReplaces:
                return true;
            case SceneColorUse::kModifies:
                return false;
        }
    }
    return false; // la mise à l'échelle et les post-traitements lisent la cible du renderer
}

core::Result<> SceneRenderer::declareGraph(const UpscaleTarget &output, bool intoOutput)
{
    graph_.reset();
    graphImports_ = {};
    const rhi::Extent2D renderSize{static_cast<std::uint32_t>(frameWidth_), static_cast<std::uint32_t>(frameHeight_)};
    RenderGraphBuilder::Resources known;
    known.renderSize = renderSize;
    known.outputSize = output.size;
    known.sceneFormat = intoOutput ? output.format : sceneTarget_.info().colorFormats[0];
    if (intoOutput)
    {
        known.output = graph_.importTexture("output", output.texture, {.format = output.format, .size = output.size});
        known.sceneColor = known.output;
    }
    else
    {
        known.sceneColor =
            graph_.importTexture("scene.color", sceneTarget_.color(0), {.format = sceneTarget_.info().colorFormats[0], .size = renderSize});
    }
    for (const Aov aov : aovLayout_.set().list())
    {
        const AovInfo &info = aovInfo(aov);
        const RgTexture texture =
            graph_.importTexture(aov == Aov::kMotion ? std::string("scene.motion") : "scene.aov." + std::string(info.name),
                                 sceneTarget_.color(*aovLayout_.index(aov)), {.format = info.format, .size = renderSize});
        known.aovs[static_cast<std::size_t>(aov)] = texture;
        if (aov == Aov::kMotion)
        {
            known.motionVectors = texture;
        }
    }
    if (!sceneTarget_.depth().isNull())
    {
        known.sceneDepth =
            graph_.importTexture("scene.depth", sceneTarget_.depth(), {.format = rhi::Format::kD32Float, .size = renderSize});
    }
    if (!output.texture.isNull() && !intoOutput)
    {
        known.output = graph_.importTexture("output", output.texture, {.format = output.format, .size = output.size});
    }
    graphImports_.output = known.output;
    graphImports_.sceneColor = known.sceneColor;
    graphImports_.sceneDepth = known.sceneDepth;
    graphImports_.aovs = known.aovs;

    featureFrameBindings_.clear(); // redéclarées par les plugins à chaque reconstruction

    // ── Pré-passe de profondeur (REN-04) : mêmes attachements que la scène, profondeur seule ─────────────────────────
    const bool prepass = prepassThisFrame_ && known.sceneDepth.valid();
    if (prepass)
    {
        auto depth =
            graph_.addPass("depth-prepass", PassType::kRaster, [this](RenderPassContext &ctx) { return playDraws(ctx.encoder(), true); });
        // G1381 : mêmes attachements que la scène (ses pipelines sont construits pour eux), mais la pré-passe n'en écrit aucun, sauf
        // les normales quand l'éclairage à demi-résolution les lit (drapeau 3, G1312) : les autres ne sont ni effacés ni chargés ici,
        // la passe de scène les efface avant de les écrire.
        depth.writeColor(known.sceneColor, rhi::LoadOp::kDontCare);
        for (const Aov aov : aovLayout_.set().list())
        {
            const bool written = prepassFlag() == 3 && aov == Aov::kNormals;
            depth.writeColor(known.aovs[static_cast<std::size_t>(aov)], written ? rhi::LoadOp::kClear : rhi::LoadOp::kDontCare,
                             aovInfo(aov).clear);
        }
        depth.writeDepth(known.sceneDepth, frameOptions_.clearDepth ? rhi::LoadOp::kClear : rhi::LoadOp::kLoad, 0.0f);
    }

    // ── Éclairage à demi-résolution (G1312) : après la pré-passe, avant la scène qui le lit ───────────────────────────
    std::optional<HalfLightingTargets> halfTargets;
    if (halfTiles_ != 0 && prepass)
    {
        auto targets = half_.declareGuide(graph_, pipelines_, known.sceneDepth, known.aovs[static_cast<std::size_t>(Aov::kNormals)]);
        if (!targets)
        {
            return std::unexpected(targets.error());
        }
        halfTargets = *targets;
        featureFrameBindings_.push_back({.binding = kHalfLightingBinding,
                                         .type = rhi::BindingType::kSampledTexture,
                                         .texture = half_.texture(),
                                         .sampler = half_.sampler()});
        RenderGraphBuilder builder(graph_, known, device_.capabilities(), "scene", &featureFrameBindings_);
        for (RenderFeature *feature : halfFeatures_)
        {
            if (auto r = feature->declareHalfLighting(builder, *halfTargets); !r)
            {
                return makeError(r.error().code, "feature '" + feature->name() + "': " + r.error().message, r.error().where);
            }
        }
        if ((halfTiles_ & halfTileBit(kHalfAreaTile)) != 0) // G1380
        {
            if (auto r = half_.declareArea(graph_, pipelines_, *halfTargets); !r)
            {
                return r;
            }
        }
    }

    // ── Passe de scène : joue les dessins enregistrés ────────────────────────────────────────────────────────────────
    {
        auto scene = graph_.addPass("scene", PassType::kRaster, [this](RenderPassContext &ctx) { return playDraws(ctx.encoder()); });
        // Surdessin : le comptage s'additionne sur un fond noir, quelle que soit la couleur de fond demandée.
        scene.writeColor(known.sceneColor, rhi::LoadOp::kClear,
                         debugView_ == DebugView::kOverdraw ? std::array<float, 4>{0.0f, 0.0f, 0.0f, 0.0f} : frameOptions_.clearColor);
        for (const Aov aov : aovLayout_.set().list()) // les AOV sont effacés à leur valeur « rien » (aov.hpp), pas à la couleur de fond
        {
            scene.writeColor(known.aovs[static_cast<std::size_t>(aov)], rhi::LoadOp::kClear, aovInfo(aov).clear);
        }
        if (known.sceneDepth.valid())
        {
            const bool clear = frameOptions_.clearDepth && !prepass; // après la pré-passe : sa profondeur est gardée
            scene.writeDepth(known.sceneDepth, clear ? rhi::LoadOp::kClear : rhi::LoadOp::kLoad, 0.0f); // reverse-Z : 0 au loin
        }
        if (halfTargets)
        {
            scene.read(halfTargets->target);
        }
    }

    // ── M10 bis L9 (REN-38) : copie de la scène opaque avec mips, puis dessins transmissifs qui la lisent ────────────────
    // Déclarées après la scène et avant les plugins : les transparents (TransparentFeature, OIT) et les post-traitements passent
    // après, la copie ne contient que la scène opaque.
    if (transmissionThisFrame_)
    {
        if (auto r = ensureTransmissionColor(renderSize, frameColorFormat()); !r)
        {
            return r;
        }
        const RgTexture copy =
            graph_.importTexture("scene.transmission", transmissionColor_,
                                 {.format = transmissionFormat_,
                                  .size = renderSize,
                                  .mipLevels = static_cast<std::uint32_t>(std::bit_width(std::max(renderSize.width, renderSize.height))),
                                  .usage = rhi::TextureUsage::kSampled | rhi::TextureUsage::kRenderTarget});
        const RgTexture sceneColor = known.sceneColor;
        graph_
            .addPass("transmission.copy", PassType::kGeneric,
                     [this, sceneColor](RenderPassContext &ctx) { return copyTransmissionColor(ctx, sceneColor); })
            .read(sceneColor)
            .write(copy);
        auto pass = graph_.addPass("transmission", PassType::kRaster,
                                   [this](RenderPassContext &ctx) { return playDraws(ctx.encoder(), false, true); });
        pass.read(copy);
        pass.writeColor(known.sceneColor, rhi::LoadOp::kLoad);
        for (const Aov aov : aovLayout_.set().list()) // mêmes attachements que la scène (les pipelines sont construits pour eux)
        {
            pass.writeColor(known.aovs[static_cast<std::size_t>(aov)], rhi::LoadOp::kLoad);
        }
        if (known.sceneDepth.valid())
        {
            pass.writeDepth(known.sceneDepth, rhi::LoadOp::kLoad);
        }
        featureFrameBindings_.push_back({.binding = kTransmissionColorBinding,
                                         .type = rhi::BindingType::kSampledTexture,
                                         .texture = transmissionColor_,
                                         .sampler = transmissionSampler_});
    }

    // ── Historique (ressources de l'image, voir buildGraph) ──────────────────────────────────────────────────────────
    const bool history = needsHistory();
    RgTexture previousHistory;
    RgTexture nextHistory;
    if (history)
    {
        if (!passPreviousHistory_.isNull())
        {
            previousHistory = graph_.importTexture("history.previous", passPreviousHistory_, {.size = renderSize});
        }
        nextHistory = graph_.importTexture("history.next", history_[passNextHistory_].color(0), {.size = renderSize});
    }
    graphImports_.previousHistory = previousHistory;
    graphImports_.nextHistory = nextHistory;

    // ── Mise à l'échelle (ou copie 1:1) vers la sortie ────────────────────────────────────────────────────────────────
    std::optional<RenderGraph::PassBuilder> presentPass;
    if (presenter_ != nullptr)
    {
        // G1344 : le dernier effet écrit la sortie à la place de la copie ; il ajoute ses lectures dans `declarePasses`.
        presentPass = graph_.addPass(presenter_->name(), PassType::kRaster,
                                     [this](RenderPassContext &ctx) { return presenter_->presentScene(ctx, passOutput_.format); });
        presentPass->writeColor(known.output, rhi::LoadOp::kDontCare);
    }
    else if (!intoOutput && (modeRuns() || !scaled()))
    {
        if (!known.output.valid())
        {
            return makeError(ErrorCode::kInvalidArgument, "SceneRenderer::endFrame: the output texture is null");
        }
        auto upscale =
            graph_.addPass("upscale", PassType::kGeneric,
                           [this](RenderPassContext &ctx) -> core::Result<>
                           {
                               const UpscaleTarget &output = passOutput_;
                               FrameContext context{device_, ctx.encoder(), *blit_};
                               if (!modeRuns())
                               {
                                   // Sans mise à l'échelle (ou sans mode), l'ancien rendu allait droit à l'écran : on garde une copie 1:1.
                                   return blit_->copy(ctx.encoder(), sceneTarget_.color(0), blit_->nearestSampler(), output.texture,
                                                      output.format, "present");
                               }
                               if (activeUpscaleMode_->advanced())
                               {
                                   auto *advanced = static_cast<IAdvancedUpscaleMode *>(activeUpscaleMode_); // advanced() : pas de RTTI
                                   UpscaleInput input;
                                   input.color = sceneTarget_.color(0);
                                   input.depth = sceneTarget_.depth();
                                   input.motionVectors = aovLayout_.set().has(Aov::kMotion) ? sceneTarget_.color(1) : rhi::TextureHandle{};
                                   input.historyColor = passPreviousHistory_;
                                   input.renderResolution = {static_cast<float>(frameWidth_), static_cast<float>(frameHeight_)};
                                   // Taille de la texture de sortie (celle que le mode écrit), comme l'adaptateur `upscale()` : elle peut
                                   // différer de `setOutputResolution` (`endFrame(rhi::TextureHandle)` étire la scène sur la texture).
                                   input.outputResolution = {static_cast<float>(output.size.width), static_cast<float>(output.size.height)};
                                   input.jitter = currentJitter_;
                                   input.deltaTimeSeconds = deltaTime_;
                                   // A147 : un mode qui garde son propre historique (TAAU, à la taille de sortie) reçoit la demande de
                                   // l'application, et une réinitialisation s'il n'a pas tourné à l'image précédente (mise à l'échelle
                                   // coupée une image, image ratée) : les matrices « précédentes » ont avancé sans lui, son historique ne
                                   // leur correspond plus. Le choix se fait sur le mode lui-même : un générateur d'images peut demander
                                   // l'historique du renderer (revue CodeRabbit de #126).
                                   const bool ownHistory = !advanced->requirements().needsHistory;
                                   const bool continuous = advancedRan_ && advancedRunFrame_ + 1 == frameIndex_;
                                   input.resetHistory = ownHistory ? (passResetRequested_ || !continuous) : passResetHistory_;
                                   UpscaleOutput out;
                                   out.output = output.texture;
                                   advancedRan_ = false; // seule une exécution réussie garde la continuité
                                   if (auto r = advanced->execute(context, input, out); !r)
                                   {
                                       return r;
                                   }
                                   advancedRan_ = true;
                                   advancedRunFrame_ = frameIndex_;
                                   if (ownHistory)
                                   {
                                       resetHistoryNextFrame_ = false; // demande transmise (sans passe « history » pour la consommer)
                                   }
                                   return core::Result<>{};
                               }
                               return activeUpscaleMode_->upscale(context, sceneTarget_, output);
                           });
        // readFinal : les post-traitements des plugins, déclarés plus tard, s'exécutent avant la mise à l'échelle.
        upscale.readFinal(known.sceneColor).write(known.output);
        if (known.sceneDepth.valid())
        {
            upscale.readFinal(known.sceneDepth);
        }
        if (known.motionVectors.valid())
        {
            upscale.readFinal(known.motionVectors);
        }
        if (previousHistory.valid())
        {
            upscale.read(previousHistory);
        }
    }

    // ── Génération d'images ───────────────────────────────────────────────────────────────────────────────────────────
    if (frameGenMode_ != nullptr)
    {
        auto generation =
            graph_.addPass("frame-generation", PassType::kGeneric,
                           [this](RenderPassContext &ctx) -> core::Result<>
                           {
                               const UpscaleTarget &output = passOutput_;
                               FrameContext context{device_, ctx.encoder(), *blit_};
                               FrameGenerationInput input;
                               input.currentColor = sceneTarget_.color(0);
                               input.previousColor = passPreviousHistory_;
                               input.depth = sceneTarget_.depth();
                               input.motionVectors = aovLayout_.set().has(Aov::kMotion) ? sceneTarget_.color(1) : rhi::TextureHandle{};
                               input.renderResolution = {static_cast<float>(frameWidth_), static_cast<float>(frameHeight_)};
                               input.outputResolution = {static_cast<float>(output.size.width), static_cast<float>(output.size.height)};
                               input.jitter = currentJitter_;
                               input.deltaTimeSeconds = deltaTime_;
                               input.resetHistory = passResetHistory_;
                               FrameGenerationOutput out;
                               if (auto r = frameGenMode_->generateFrame(context, input, out); !r)
                               {
                                   return r;
                               }
                               generatedFrame_ = out.generatedFrame;
                               return core::Result<>{};
                           });
        generation.readFinal(known.sceneColor).sideEffect(); // son image appartient au mode : effet hors du graphe
        if (previousHistory.valid())
        {
            generation.read(previousHistory);
        }
        if (known.sceneDepth.valid())
        {
            generation.readFinal(known.sceneDepth);
        }
        if (known.motionVectors.valid())
        {
            generation.readFinal(known.motionVectors);
        }
    }

    // ── Copie de l'image courante dans l'historique, après ses lecteurs ──────────────────────────────────────────────
    if (history)
    {
        graph_
            .addPass("history", PassType::kGeneric,
                     [this](RenderPassContext &ctx) -> core::Result<>
                     {
                         const std::uint32_t next = passNextHistory_;
                         if (auto r = blit_->copy(ctx.encoder(), sceneTarget_.color(0), blit_->nearestSampler(), history_[next].color(0),
                                                  rhi::Format::kRGBA8Unorm, "history");
                             !r)
                         {
                             return r;
                         }
                         historyWritten_ = true; // publié par endFrame seulement si tout le graphe réussit
                         lastHistory_ = next;
                         resetHistoryNextFrame_ = false; // la demande de réinitialisation a été transmise avec un historique neuf
                         return {};
                     })
            .readFinal(known.sceneColor)
            .write(nextHistory);
    }

    // ── Plugins (préparés par buildGraph) ─────────────────────────────────────────────────────────────────────────────
    RenderGraphBuilder builder(graph_, known, device_.capabilities(), "scene", &featureFrameBindings_);
    // G1341 : un effet qui remplace la scène écrit dans la couleur de rechange de la cible, échangée avec la première avant
    // l'exécution (endFrame) : `sceneTarget_.color(0)` est toujours l'image finie pour ce qui passe après les effets.
    builder.provideNextSceneColor(
        [this, intoOutput, renderSize](rhi::Format format) -> RgTexture
        {
            if (intoOutput || sceneTarget_.info().colorFormats.front() != format)
            {
                return {};
            }
            auto next = sceneTarget_.alternateColor();
            if (!next)
            {
                LOG_WARNING("SceneRenderer: no second scene color (", next.error().message, "); effects copy the scene instead");
                return {};
            }
            graphImports_.nextScene = graph_.importTexture("scene.color.next", *next, {.format = format, .size = renderSize});
            return graphImports_.nextScene;
        });
    if (presentPass)
    {
        builder.setPresentPass(presenter_, *presentPass);
    }
    builder.setPixelStages(stageHost_, stages_); // G1442
    for (std::size_t i = 0; i < features_.size(); ++i)
    {
        builder.setAdditionAccepted(acceptsAdditionAfter(i));       // G1343
        builder.setSceneColorHandOffAllowed(sceneReplacedAfter(i)); // G1430 ; dans la clé du graphe
        if (auto r = features_[i]->declarePasses(builder); !r)
        {
            return makeError(r.error().code, "feature '" + features_[i]->name() + "': " + r.error().message, r.error().where);
        }
        if (features_[i].get() == presenter_) // G1491
        {
            graphImports_.sceneReplaced = builder.sceneReplaced();
            builder.continueOnOutput(output.format);
        }
    }
    if (presenter_ == nullptr)
    {
        graphImports_.sceneReplaced = builder.sceneReplaced();
    }
    if (!graphImports_.nextScene.valid())
    {
        sceneTarget_.releaseAlternateColor(); // plus aucun effet ne remplace la scène : sa mémoire est rendue
    }
    const RgTexture finalScene = builder.resources().sceneColor;
    if (finalScene != known.sceneColor)
    {
        for (const char *reader : {"upscale", "frame-generation", "history"}) // déclarées avant les effets
        {
            if (auto pass = graph_.pass(reader))
            {
                pass->readFinal(finalScene);
            }
        }
    }

    // ── Post-traitements (IPostProcessPass) : modifient la cible de la scène, dans l'ordre d'ajout ────────────────────
    // Déclarés APRÈS les plugins : les écrivains de la scène s'exécutent dans leur ordre de déclaration, donc les post-traitements
    // voient la passe principale complète (3D opaque, transparents, 2D du monde : docs/03 §11) et les effets des plugins. La mise à
    // l'échelle, la génération d'images et l'historique, déclarés avant, lisent la scène avec readFinal : ils passent après eux.
    for (std::size_t i = 0; i < postProcessPasses_.size(); ++i)
    {
        IPostProcessPass *post = postProcessPasses_[i].get();
        std::string name = "post." + post->name();
        if (graph_.pass(name))
        {
            name += "#" + std::to_string(i);
        }
        graph_
            .addPass(std::move(name), PassType::kGeneric,
                     [this, post](RenderPassContext &ctx)
                     {
                         FrameContext context{device_, ctx.encoder(), *blit_};
                         return post->process(context, sceneTarget_);
                     })
            .read(finalScene)
            .write(finalScene);
    }
    return {};
}

core::Result<> SceneRenderer::endFrame(rhi::TextureHandle output)
{
    auto desc = device_.textureDesc(output);
    if (!desc)
    {
        // Texture inconnue : passée nulle, refusée par endFrame quel que soit le graphe (revue PR #37), qui ferme l'image ouverte
        // comme un endFrame qui échoue : les dessins ne passent pas à l'image suivante.
        return endFrame(UpscaleTarget{rhi::TextureHandle{}, rhi::Format::kRGBA8Unorm, {}});
    }
    return endFrame(UpscaleTarget{output, desc->format, {desc->size.width, desc->size.height}});
}

void SceneRenderer::abortFrame()
{
    if (!frameOpen_)
    {
        return;
    }
    // Sortie nulle : endFrame ferme l'image (EndOfFrame) et la refuse avant toute mise à jour ou exécution ; ce refus est attendu.
    [[maybe_unused]] const core::Result<> refused = endFrame(UpscaleTarget{});
}

core::Result<> SceneRenderer::endFrame(const UpscaleTarget &output)
{
    if (!frameOpen_)
    {
        return makeError(ErrorCode::kInvalidArgument, "SceneRenderer::endFrame: no frame is open");
    }
    // Cycle de vie : enregistrement (frameOpen_) -> exécution (executing_ : beginFrame refusé) -> disponible, après le nettoyage
    // ci-dessous, que l'image réussisse ou non.
    frameOpen_ = false;
    executing_ = true;
    generatedFrame_ = {}; // pas de handle d'une image précédente si cette fin d'image échoue avant la génération
    rhi::CommandEncoder &encoder = *encoder_;
    encoder_ = nullptr;
    // Historique (REN-19) : l'état de l'image précédente est lu avant toute opération qui peut échouer, puis invalidé ; il n'est
    // republié qu'après la réussite de la copie ET du graphe entier.
    const bool hadHistory = historyValid_;
    historyValid_ = false;
    historyWritten_ = false;
    // Les dessins enregistrés et les dépôts des plugins ne survivent pas à l'image, qu'elle réussisse ou non.
    struct EndOfFrame
    {
        SceneRenderer &self;
        ~EndOfFrame()
        {
            self.draws_.clear();
            self.plays_.clear();
            self.mergedDraws_.clear();
            self.geometry_.clear();
            self.debugVertices_.clear();
            self.ringBytes_.clear();
            self.half_.frameEnded();
            for (const auto &feature : self.features_)
            {
                feature->frameEnded();
            }
            // Un plugin a pu détruire dans frameEnded un tampon qu'il liait : ses liaisons ne servent pas à l'image suivante, qui
            // les redéclare (revue CodeRabbit PR #12).
            self.featureFrameBindings_.clear();
            self.executing_ = false;
            for (const std::string &name : std::exchange(self.pendingRemovals_, {}))
            {
                self.removeFeature(name); // retraits demandés pendant l'image
            }
            for (const std::string &name : std::exchange(self.pendingPostRemovals_, {}))
            {
                self.removePostProcessPass(name); // retraits demandés pendant l'exécution du graphe
            }
        }
    } endOfFrame{*this};

    // Sortie nulle (ou texture inconnue de `endFrame(rhi::TextureHandle)`) : refusée avant le graphe, quel que soit le mode (à
    // échelle réduite sans mode, aucune passe ne la lirait et l'image passerait pour réussie). endOfFrame ferme l'image.
    if (output.texture.isNull())
    {
        return makeError(ErrorCode::kInvalidArgument, "SceneRenderer::endFrame: the output texture is null or unknown");
    }
    if (auto r = updateFrameData(); !r)
    {
        return r;
    }
    cullDraws();
    if (auto r = mergeDraws(); !r) // G1462 : ajoute ses lignes à l'anneau
    {
        return r;
    }
    if (auto r = uploadFrameRing(); !r)
    {
        return r;
    }
    if (auto r = rebuildFrameGroup(activeLights(), false); !r) // le tampon de la zone a pu grandir
    {
        return r;
    }
    const bool severalLights =
        std::ranges::any_of(draws_, [frameLights = &activeLights()](const SceneDraw &draw) { return draw.lights != frameLights; });
    halfEmptied_ = severalLights && halfTiles_ != 0 && featureHalfTiles() == 0 && halfEdges_ == HalfLightingEdges::kExact;
    half_.setEmptied(halfEmptied_);
    if (halfEmptied_)
    {
        LOG_WARNING(
            "SceneRenderer: draws of one frame use several LightManagers: their lights are computed for each pixel, no longer at half "
            "resolution (setHalfAreaLights)");
    }
    if (auto r = buildGraph(output, hadHistory); !r)
    {
        return r;
    }
    // Les plugins ont pu ajouter des liaisons au groupe 0 (addFrameBinding) : le groupe les suit avant l'exécution.
    if (auto r = rebuildFrameGroup(activeLights(), true); !r)
    {
        return r;
    }
    // Les liaisons des plugins (clusters du forward+, REN-04) sont calculées pour les lumières actives à endFrame : un dessin
    // enregistré avec un autre LightManager lirait des listes d'indices d'un autre tampon. Refusé plutôt que rendu faux.
    if (severalLights && std::ranges::any_of(featureFrameBindings_, [this](const rhi::BindGroupEntry &entry)
                                             { return !halfEmptied_ || entry.binding != kHalfLightingBinding; }))
    {
        return makeError(ErrorCode::kUnsupported,
                         "SceneRenderer::endFrame: plugin frame bindings (forward+ clusters) are built for the lights "
                         "active at endFrame; a draw was recorded with another LightManager");
    }
    if (graphImports_.sceneReplaced)
    {
        sceneTarget_.swapAlternateColor(); // G1341 : le graphe garde ses ressources importées ; `color(0)` est la scène finie
    }
    if (auto r = graph_.execute(encoder); !r)
    {
        graphValid_ = false; // une passe a échoué : l'image suivante redéclare tout
        // Une passe suivante a pu échouer après la mise à l'échelle : l'encodeur abandonne aussi ses commandes, son
        // historique n'a pas été écrit pour ces matrices (revue CodeRabbit de #126).
        advancedRan_ = false;
        return r;
    }
    historyValid_ = historyWritten_;
    return {};
}

core::Result<> SceneRenderer::saveColorPng(const std::filesystem::path &path) const
{
    if (!sceneTarget_.valid())
    {
        return makeError(ErrorCode::kInvalidArgument, "SceneRenderer::saveColorPng: nothing was rendered yet");
    }
    if (renderedIntoOutput_)
    {
        return makeError(ErrorCode::kUnsupported,
                         "SceneRenderer::saveColorPng: the last frame was drawn into the output (setRenderIntoOutput), "
                         "the scene target does not hold the finished picture");
    }
    return savePng(device_, sceneTarget_.color(0), path);
}

} // namespace orosmo::renderer
