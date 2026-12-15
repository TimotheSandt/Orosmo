// M10 L7c-7 (REN-16, A138) : lightmaps dans `Application` ; voir application_lightmaps.hpp.
#include "application_lightmaps.hpp"

#include <orosmo/core/log.hpp>
#include <orosmo/core/tasks.hpp>
#include <orosmo/renderer/lightmap_feature.hpp>
#include <orosmo/renderer/lightmap_gpu_tracer.hpp>
#include <orosmo/renderer/material.hpp>
#include <orosmo/renderer/mesh.hpp>
#include <orosmo/renderer/mesh_builder.hpp>
#include <orosmo/renderer/scene_renderer.hpp>
#include <orosmo/renderer/shadow_feature.hpp>
#include <orosmo/renderer/texture.hpp>
#include <orosmo/scene/transform.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace orosmo::app::detail
{

namespace
{

// Matrice d'un dessin `kSingle` : celle de l'entité, puis la taille propre du dessin (comme `SceneRenderSystem::draw`).
glm::mat4 drawMatrixOf(const scene::Transform &t, const core::Vec3 &size)
{
    const glm::mat4 world = scene::relativeMatrix(t, core::WorldPosition{});
    return size == core::Vec3(1.0f) ? world : glm::scale(world, glm::vec3(size));
}

// Albédo et émission vus par les rebonds, comme les shaders les montrent : la couleur des sommets pour un maillage sans matériau
// ; le facteur de base du matériau PBR, multiplié par la couleur moyenne de sa carte quand elle est connue (`Texture::average`).
// L'émission est celle de `SceneRenderSystem` (lueur, ou émission du matériau), SAUF pour un objet dont la lueur éclaire déjà les
// autres en temps réel (`emissiveLighting`, M10 L5) : la compter aussi dans la lightmap l'ajouterait deux fois (G1025).
// M10 L7c-8 : `pbr` est le matériau du maillage d'une forme, ou celui du dessin d'un modèle ; `glow` et `emissiveLighting` ceux
// du composant.
renderer::LightmapMaterial materialOf(const renderer::PbrMaterial *pbr, const core::Vec4 &glow, bool emissiveLighting,
                                      const glm::vec3 &vertexColor)
{
    renderer::LightmapMaterial material;
    if (pbr != nullptr)
    {
        glm::vec3 base(pbr->params().baseColorFactor);
        if (const auto &map = pbr->desc().maps[static_cast<std::size_t>(renderer::PbrMap::kBaseColor)]; map && map->average())
            base *= glm::vec3(*map->average());
        material.baseColor = base;
        material.doubleSided = pbr->doubleSided();
    }
    else
        material.baseColor = vertexColor;
    if (!emissiveLighting)
    {
        if (pbr == nullptr || glow.w > 0.0f)
            material.emission = {glow.x, glow.y, glow.z};
        else
        {
            material.emission = pbr->params().emissive;
            if (const auto &map = pbr->desc().maps[static_cast<std::size_t>(renderer::PbrMap::kEmissive)]; map && map->average())
                material.emission *= glm::vec3(*map->average());
        }
    }
    material.baseColor = glm::clamp(material.baseColor, glm::vec3(0.0f), glm::vec3(1.0f));
    material.emission = glm::max(material.emission, glm::vec3(0.0f));
    return material;
}

// Ordre canonique de deux objets : par empreinte (géométrie exacte, compteurs, transformation, échelle, résolution).
bool before(const renderer::LightmapObjectFingerprint &a, const renderer::LightmapObjectFingerprint &b)
{
    if (a.geometry != b.geometry)
        return a.geometry < b.geometry;
    if (a.vertexCount != b.vertexCount)
        return a.vertexCount < b.vertexCount;
    if (a.indexCount != b.indexCount)
        return a.indexCount < b.indexCount;
    for (int column = 3; column >= 0; --column) // la translation d'abord : deux copies d'un objet diffèrent d'abord par leur place
        for (int row = 0; row < 4; ++row)
            if (a.transform[column][row] != b.transform[column][row])
                return a.transform[column][row] < b.transform[column][row];
    if (a.lightmapScale != b.lightmapScale)
        return a.lightmapScale < b.lightmapScale;
    return a.resolution < b.resolution;
}

bool unitSquare(const std::vector<core::Vec2> &uvs, std::size_t vertices)
{
    return uvs.size() == vertices &&
           std::ranges::all_of(uvs, [](const core::Vec2 &uv) { return uv.x >= 0.0f && uv.x <= 1.0f && uv.y >= 0.0f && uv.y <= 1.0f; });
}

// Géométrie d'un maillage GPU d'un modèle : la primitive que `RenderModel` a envoyée (`flatShaded` sans normales). `receives` :
// ses UV2 sont utilisables ; sinon elles valent 0 (l'objet cache et renvoie la lumière, il n'a pas de place dans l'atlas).
struct ModelGeometry
{
    std::shared_ptr<const LightmapGeometry> geometry;
    bool receives = false;
};

ModelGeometry modelGeometryOf(const assets::Model &model, const assets::RenderModel::MeshSource &source)
{
    const assets::MeshPrimitive &written = model.meshes[source.mesh].primitives[source.primitive];
    const std::optional<assets::MeshPrimitive> flat = assets::flatShaded(written);
    const assets::MeshPrimitive &primitive = flat ? *flat : written;
    auto geometry = std::make_shared<LightmapGeometry>();
    geometry->positions.assign(primitive.positions.begin(), primitive.positions.end());
    geometry->normals.assign(primitive.normals.begin(), primitive.normals.end());
    geometry->indices = primitive.indices;
    geometry->source = written.sourceFingerprint; // M10 bis (G1090) : celle des sources, gardée par le `.asset`
    const bool receives = unitSquare(primitive.uv1, primitive.positions.size());
    if (receives)
        geometry->lightmapUvs.assign(primitive.uv1.begin(), primitive.uv1.end());
    else
        geometry->lightmapUvs.assign(primitive.positions.size(), glm::vec2(0.0f));
    return {std::move(geometry), receives};
}

} // namespace

bool lightmapModelMoves(const assets::Model &model) noexcept { return !model.skins.empty() || !model.animations.empty(); }

std::size_t lightmapModelItems(const anim::AnimatedModel &model)
{
    const assets::RenderModel &render = model.renderModel();
    std::size_t count = 0;
    for (const assets::RenderModel::Item &item : render.items())
    {
        const assets::RenderModel::MeshSource &source = render.meshSource(item.mesh);
        const assets::MeshPrimitive &primitive = model.model().meshes[source.mesh].primitives[source.primitive];
        count += render.mesh(item.mesh).hasLightmapUvs() && unitSquare(primitive.uv1, primitive.positions.size()) ? 1u : 0u;
    }
    return count;
}

std::shared_ptr<const LightmapGeometry> lightmapGeometryOf(const renderer::MeshBuilder &builder)
{
    if (!builder.lightmapUvsEnabled() || builder.vertexCount() == 0)
        return nullptr;
    auto uvs = builder.lightmapUvs();
    if (!uvs)
        return nullptr;
    auto geometry = std::make_shared<LightmapGeometry>();
    geometry->lightmapUvs = std::move(*uvs);
    geometry->indices = builder.indices();
    geometry->positions.reserve(builder.vertexCount());
    geometry->normals.reserve(builder.vertexCount());
    glm::dvec3 color(0.0);
    for (const renderer::MeshVertex &v : builder.vertices())
    {
        geometry->positions.push_back(v.position);
        geometry->normals.push_back(v.normal);
        color += glm::dvec3(v.color);
    }
    geometry->vertexColor = glm::vec3(color / static_cast<double>(builder.vertexCount()));
    return geometry;
}

std::uint64_t LightmapGeometries::key(core::Handle<renderer::Mesh> mesh) noexcept
{
    return (static_cast<std::uint64_t>(mesh.index) << 32) | mesh.generation;
}

void LightmapGeometries::add(core::Handle<renderer::Mesh> mesh, std::shared_ptr<const LightmapGeometry> geometry)
{
    if (mesh.valid() && geometry)
        byMesh_[key(mesh)] = std::move(geometry);
}

std::shared_ptr<const LightmapGeometry> LightmapGeometries::find(core::Handle<renderer::Mesh> mesh) const
{
    const auto found = byMesh_.find(key(mesh));
    return found != byMesh_.end() ? found->second : nullptr;
}

void LightmapGeometries::prune(const SceneResources &resources)
{
    std::erase_if(
        byMesh_, [&resources](const auto &entry)
        { return !resources.meshes.contains({static_cast<std::uint32_t>(entry.first >> 32), static_cast<std::uint32_t>(entry.first)}); });
}

renderer::LightmapAtlasInstance LightmapContributor::instance() const
{
    renderer::LightmapAtlasInstance out;
    out.positions = geometry->positions;
    out.normals = geometry->normals;
    out.lightmapUvs = geometry->lightmapUvs;
    out.indices = geometry->indices;
    out.transform = transform;
    out.lightmapScale = lightmapScale;
    out.resolution = resolution;
    return out;
}

renderer::LightmapObjectFingerprint LightmapContributor::fingerprint() const
{
    const renderer::LightmapAtlasInstance made = instance();
    renderer::LightmapObjectFingerprint print = renderer::lightmapSceneFingerprint(std::span(&made, 1)).objects.front();
    if (geometry->source)
    {
        print.geometry = geometry->source->hash;
        print.vertexCount = geometry->source->vertexCount;
        print.indexCount = geometry->source->indexCount;
    }
    return print;
}

namespace
{

// Empreinte « SCNH » des récepteurs (les `receivers` premiers objets), dans l'ordre canonique.
renderer::LightmapSceneFingerprint receiverFingerprint(const LightmapContributors &contributors)
{
    renderer::LightmapSceneFingerprint print;
    print.objects.reserve(contributors.receivers);
    for (std::size_t i = 0; i < contributors.receivers; ++i)
        print.objects.push_back(contributors.objects[i].fingerprint());
    return print;
}

} // namespace

LightmapContributors gatherLightmapContributors(SceneRenderSystem &system, SceneResources &resources, const LightmapGeometries &geometries)
{
    LightmapContributors out;
    scene::World &world = system.world();
    world.updateTransforms();
    std::vector<LightmapContributor> receivers;
    std::vector<LightmapContributor> others;
    world.view(world.transformType(), system.types().mesh)
        .each(
            [&](scene::Entity entity, scene::Transform &t, MeshRenderer &c)
            {
                if (!c.contributeGI || !c.visible)
                    return;
                const renderer::Mesh *mesh = resources.meshes.get(c.mesh);
                std::shared_ptr<const LightmapGeometry> geometry = mesh != nullptr ? geometries.find(c.mesh) : nullptr;
                if (c.mode != DrawMode::kSingle || geometry == nullptr)
                {
                    ++out.skipped;
                    return;
                }
                LightmapContributor object;
                object.entity = entity;
                object.mesh = c.mesh;
                object.geometry = std::move(geometry);
                object.transform = drawMatrixOf(t, c.size);
                object.lightmapScale = std::isfinite(c.lightmapScale) && c.lightmapScale > 0.0f ? c.lightmapScale : 1.0f;
                object.resolution = c.lightmapResolution;
                object.receives = c.receiveGI == ReceiveGI::kLightmaps && mesh->hasLightmapUvs();
                object.material = materialOf(mesh->material().get(), c.glow, c.emissiveLighting, object.geometry->vertexColor);
                if (auto measured = renderer::measureLightmapInstance(object.instance()); !measured)
                {
                    LOG_WARNING("lightmaps: an object that contributes is ignored: ", measured.error().message);
                    ++out.skipped;
                    return;
                }
                (object.receives ? receivers : others).push_back(std::move(object));
            });
    // M10 L7c-8 : les modèles, un objet par dessin (nœud × primitive). La géométrie d'une primitive est faite une fois par modèle.
    world.view(world.transformType(), system.types().animatedModel)
        .each(
            [&](scene::Entity entity, scene::Transform &t, AnimatedModelComponent &c)
            {
                if (!c.contributeGI || !c.visible)
                    return;
                const anim::AnimatedModel *model = resources.animatedModels.get(c.model);
                if (model == nullptr || c.mode != DrawMode::kSingle || lightmapModelMoves(model->model()))
                {
                    ++out.skippedModels;
                    return;
                }
                const assets::RenderModel &render = model->renderModel();
                const glm::mat4 root = scene::relativeMatrix(t, core::WorldPosition{});
                std::vector<ModelGeometry> geometries(render.meshCount());
                for (std::size_t i = 0; i < render.drawCount(); ++i)
                {
                    const assets::RenderModel::Item &item = render.items()[i];
                    ModelGeometry &made = geometries[item.mesh];
                    if (made.geometry == nullptr)
                        made = modelGeometryOf(model->model(), render.meshSource(item.mesh));
                    LightmapContributor object;
                    object.entity = entity;
                    object.model = c.model;
                    object.item = i;
                    object.geometry = made.geometry;
                    object.transform = root * render.nodeMatrices()[static_cast<std::size_t>(item.node)];
                    object.lightmapScale = std::isfinite(c.lightmapScale) && c.lightmapScale > 0.0f ? c.lightmapScale : 1.0f;
                    object.resolution = c.lightmapResolution;
                    object.receives = c.receiveGI == ReceiveGI::kLightmaps && made.receives && render.mesh(item.mesh).hasLightmapUvs();
                    object.material = materialOf(render.meshMaterial(item.mesh).get(), c.glow, c.emissiveLighting, glm::vec3(1.0f));
                    if (auto measured = renderer::measureLightmapInstance(object.instance()); !measured)
                    {
                        LOG_WARNING("lightmaps: a draw of a model that contributes is ignored: ", measured.error().message);
                        ++out.skipped;
                        continue;
                    }
                    (object.receives ? receivers : others).push_back(std::move(object));
                }
            });
    // Ordre canonique : par empreinte (une seule par objet ; l'empreinte d'une scène est celle de ses objets dans l'ordre).
    const auto sorted = [](std::vector<LightmapContributor> &objects)
    {
        std::vector<std::pair<renderer::LightmapObjectFingerprint, std::size_t>> keys;
        keys.reserve(objects.size());
        for (std::size_t i = 0; i < objects.size(); ++i)
            keys.emplace_back(objects[i].fingerprint(), i);
        std::stable_sort(keys.begin(), keys.end(), [](const auto &a, const auto &b) { return before(a.first, b.first); });
        std::vector<LightmapContributor> ordered;
        ordered.reserve(objects.size());
        for (const auto &[print, index] : keys)
            ordered.push_back(std::move(objects[index]));
        return ordered;
    };
    receivers = sorted(receivers);
    others = sorted(others);
    out.receivers = receivers.size();
    out.objects = std::move(receivers);
    out.objects.insert(out.objects.end(), std::make_move_iterator(others.begin()), std::make_move_iterator(others.end()));
    if (out.skipped > 0)
        LOG_WARNING("lightmaps: ", out.skipped,
                    " object(s) that contribute are not baked (drawn instanced, without a mesh kept with its lightmap UVs, or invalid)");
    if (out.skippedModels > 0)
        LOG_WARNING(
            "lightmaps: ", out.skippedModels,
            " model(s) that contribute are not baked (animated : a skin or an animation, drawn as a crowd, or not loaded) : lightmaps "
            "are for static objects");
    return out;
}

std::unique_ptr<LightmapBakeJob> prepareLightmapBake(SceneRenderSystem &system, SceneResources &resources,
                                                     const LightmapGeometries &geometries, const renderer::LightmapSettings &settings)
{
    LightmapContributors contributors = gatherLightmapContributors(system, resources, geometries);
    if (contributors.receivers == 0)
    {
        if (!contributors.objects.empty())
            LOG_WARNING("lightmaps: objects contribute but none receives a lightmap (receiveGI = light probes) : no lightmap baked");
        return nullptr;
    }
    auto job = std::make_unique<LightmapBakeJob>();
    job->contributors = std::move(contributors);
    system.lightmapLights(job->lights, job->roles, job->ambient);
    job->settings = settings;
    return job;
}

core::Result<renderer::LightmapData> runLightmapBake(const LightmapBakeJob &job, renderer::RenderContext *context)
{
    std::vector<renderer::LightmapAtlasInstance> instances;
    renderer::LightmapBakeInput input;
    const std::vector<LightmapContributor> &objects = job.contributors.objects;
    for (std::size_t i = 0; i < objects.size(); ++i)
    {
        const renderer::LightmapAtlasInstance instance = objects[i].instance();
        if (i < job.contributors.receivers)
            instances.push_back(instance);
        renderer::appendLightmapTriangles(input.scene, instance, static_cast<std::uint32_t>(i), static_cast<std::uint32_t>(i));
        input.scene.materials.push_back(objects[i].material);
    }
    input.instances = instances;
    input.scene.lights = job.lights;
    input.scene.sky.ambient = job.ambient;
    input.lightRoles = job.roles;
    input.settings = job.settings;
    core::TaskSystem tasks;
    // M10 bis L14 : CPU par défaut, GPU sur demande (`LightmapSettings::lightmapper`), repli sur le CPU avec un message.
    renderer::LightmapTracerChoice tracer = renderer::makeLightmapTracer(job.settings, context, &tasks);
    renderer::LightmapBakeReport report;
    const auto start = std::chrono::steady_clock::now();
    // Une cuisson GPU qui échoue en route (scène trop grande pour le traceur, périphérique perdu) est refaite sur le CPU : le
    // GPU n'est qu'un accélérateur, il ne doit pas empêcher la cuisson (G1185). Copie de l'entrée gardée pour cela.
    std::optional<renderer::LightmapBakeInput> retry;
    if (tracer.used != renderer::Lightmapper::kCpu)
        retry = input;
    auto data = renderer::bakeLightmaps(std::move(input), *tracer.tracer, &tasks, &report);
    if (!data && retry)
    {
        LOG_WARNING("lightmaps: the GPU bake failed (", data.error().message, "): baking on the CPU");
        tracer = {std::make_unique<renderer::CpuLightmapTracer>(&tasks), renderer::Lightmapper::kCpu, data.error().message};
        report = {};
        data = renderer::bakeLightmaps(std::move(*retry), *tracer.tracer, &tasks, &report);
    }
    if (!data)
        return core::makeError(data.error().code, "lightmaps: " + data.error().message);
    // M10 bis (G1090) : l'empreinte écrite est celle des objets (empreinte des sources des modèles des fichiers d'objet), la même
    // que celle que le chargement calcule, avec les sources ou les `.asset`.
    data->fingerprint = receiverFingerprint(job.contributors);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::string detail;
    if (const auto *gpu = dynamic_cast<const renderer::GpuLightmapTracer *>(tracer.tracer.get()))
    {
        // Part du GPU : scène et programme (compilé à la première cuisson), puis tracé des lots (G1187).
        detail = " (GPU: scene and program " + std::to_string(static_cast<long long>(gpu->stats().buildMs)) + " ms, trace " +
                 std::to_string(static_cast<long long>(gpu->stats().traceMs)) + " ms in " + std::to_string(gpu->stats().dispatches) +
                 " batch(es))";
    }
    LOG_INFO("Lightmaps baked: ", instances.size(), " object(s), ", report.pageCount, " page(s) of ", report.pageSize, " texels, ",
             report.texels, " texels traced, lightmapper ", renderer::lightmapperName(tracer.used), ", ", static_cast<long long>(ms), " ms",
             detail);
    return data;
}

void clearLightmapIndices(SceneRenderSystem &system)
{
    scene::World &world = system.world();
    world.view(system.types().mesh).each([](scene::Entity, MeshRenderer &c) { c.lightmapIndex = kNoLightmap; });
    system.clearModelLightmaps(); // M10 L7c-8
}

core::Result<bool> applySceneLightmaps(renderer::LightmapFeature &feature, renderer::LightManager *lights,
                                       const renderer::LightmapData &data, SceneRenderSystem &system, SceneResources &resources,
                                       const LightmapGeometries &geometries, const renderer::SceneRenderer &scene,
                                       renderer::ShadowFeature *shadows)
{
    clearLightmapIndices(system);
    const LightmapContributors contributors = gatherLightmapContributors(system, resources, geometries);
    auto applied = renderer::applyLightmaps(feature, lights, data, receiverFingerprint(contributors));
    if (!applied || !*applied)
        return applied;
    // Variante avec lightmap du programme récepteur d'ombres (programme imposé des formes de l'API simple) : la même, compilée
    // avec `SceneRenderer::lightmapShaderDefines()` (non vides maintenant que le plugin a des données).
    std::shared_ptr<renderer::ShaderProgram> receiver;
    std::shared_ptr<renderer::ShaderProgram> lightmapReceiver;
    if (shadows != nullptr)
    {
        auto plain = shadows->receiverProgramWith(scene.shaderDefines());
        auto lit = shadows->receiverProgramWith(scene.lightmapShaderDefines());
        if (plain && lit)
        {
            receiver = *plain;
            lightmapReceiver = *lit;
        }
        else
            LOG_WARNING("lightmaps: ", (!plain ? plain.error().message : lit.error().message),
                        " (the shapes that receive shadows do not read their lightmap)");
    }
    scene::World &world = system.world();
    // M10 L7c-8 : places des dessins des modèles, réunies par entité ; variante avec lightmap des programmes de chaque modèle.
    struct ModelPlaces
    {
        scene::Entity entity{};
        core::Handle<anim::AnimatedModel> model{};
        std::vector<std::uint32_t> objects;
    };
    std::vector<ModelPlaces> models; // dans l'ordre de la première place de chaque entité (peu d'entités : recherche linéaire)
    for (std::size_t i = 0; i < contributors.receivers; ++i)
    {
        const LightmapContributor &object = contributors.objects[i];
        if (object.item != kNoModelItem)
        {
            anim::AnimatedModel *model = resources.animatedModels.get(object.model);
            if (model == nullptr)
                continue;
            auto found = std::ranges::find_if(models, [&object](const ModelPlaces &m) { return m.entity == object.entity; });
            if (found == models.end())
            {
                models.push_back({object.entity, object.model, std::vector<std::uint32_t>(model->renderModel().drawCount(), kNoLightmap)});
                found = models.end() - 1;
                if (model->renderModel().lightmapDefines() != feature.lightmapShaderDefines())
                    if (auto set = model->renderModel().setLightmapDefines(model->loader().shaders(), feature.lightmapShaderDefines());
                        !set)
                        LOG_WARNING("lightmaps: ", set.error().message, " (a model does not read its lightmaps)");
            }
            if (object.item < found->objects.size())
                found->objects[object.item] = static_cast<std::uint32_t>(i);
            continue;
        }
        if (MeshRenderer *c = world.get(object.entity, system.types().mesh))
            c->lightmapIndex = static_cast<std::uint32_t>(i);
        renderer::Mesh *mesh = resources.meshes.get(object.mesh);
        if (mesh != nullptr && mesh->program() != nullptr && mesh->lightmapProgram() == nullptr && receiver != nullptr &&
            mesh->program() == receiver)
            mesh->setLightmapProgram(lightmapReceiver);
    }
    for (ModelPlaces &placed : models)
        system.setModelLightmaps(placed.entity, placed.model, std::move(placed.objects));
    return true;
}

} // namespace orosmo::app::detail
