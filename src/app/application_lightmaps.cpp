// M10 L7c-7 (REN-16, A138) : lightmaps dans `Application` ; voir application_lightmaps.hpp.
#include "application_lightmaps.hpp"

#include <orosmo/core/log.hpp>
#include <orosmo/core/tasks.hpp>
#include <orosmo/renderer/lightmap_feature.hpp>
#include <orosmo/renderer/material.hpp>
#include <orosmo/renderer/mesh.hpp>
#include <orosmo/renderer/mesh_builder.hpp>
#include <orosmo/renderer/scene_renderer.hpp>
#include <orosmo/renderer/shadow_feature.hpp>
#include <orosmo/renderer/texture.hpp>
#include <orosmo/scene/transform.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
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
renderer::LightmapMaterial materialOf(const MeshRenderer &c, const renderer::Mesh &mesh, const LightmapGeometry &geometry)
{
    renderer::LightmapMaterial material;
    const renderer::PbrMaterial *pbr = mesh.material().get();
    if (pbr != nullptr)
    {
        glm::vec3 base(pbr->params().baseColorFactor);
        if (const auto &map = pbr->desc().maps[static_cast<std::size_t>(renderer::PbrMap::kBaseColor)]; map && map->average())
            base *= glm::vec3(*map->average());
        material.baseColor = base;
        material.doubleSided = pbr->doubleSided();
    }
    else
        material.baseColor = geometry.vertexColor;
    if (!c.emissiveLighting)
    {
        if (pbr == nullptr || c.glow.w > 0.0f)
            material.emission = {c.glow.x, c.glow.y, c.glow.z};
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

} // namespace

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
    std::erase_if(byMesh_, [&resources](const auto &entry)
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
                object.material = materialOf(c, *mesh, *object.geometry);
                if (auto measured = renderer::measureLightmapInstance(object.instance()); !measured)
                {
                    LOG_WARNING("lightmaps: an object that contributes is ignored: ", measured.error().message);
                    ++out.skipped;
                    return;
                }
                (object.receives ? receivers : others).push_back(std::move(object));
            });
    // Ordre canonique : par empreinte (une seule par objet ; l'empreinte d'une scène est celle de ses objets dans l'ordre).
    const auto sorted = [](std::vector<LightmapContributor> &objects)
    {
        std::vector<std::pair<renderer::LightmapObjectFingerprint, std::size_t>> keys;
        keys.reserve(objects.size());
        for (std::size_t i = 0; i < objects.size(); ++i)
        {
            const renderer::LightmapAtlasInstance instance = objects[i].instance();
            keys.emplace_back(renderer::lightmapSceneFingerprint(std::span(&instance, 1)).objects.front(), i);
        }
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

core::Result<renderer::LightmapData> runLightmapBake(const LightmapBakeJob &job)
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
    renderer::CpuLightmapTracer tracer(&tasks);
    renderer::LightmapBakeReport report;
    auto data = renderer::bakeLightmaps(std::move(input), tracer, &tasks, &report);
    if (!data)
        return core::makeError(data.error().code, "lightmaps: " + data.error().message);
    LOG_INFO("Lightmaps baked: ", instances.size(), " object(s), ", report.pageCount, " page(s) of ", report.pageSize, " texels, ",
             report.texels, " texels traced");
    return data;
}

void clearLightmapIndices(SceneRenderSystem &system)
{
    scene::World &world = system.world();
    world.view(system.types().mesh).each([](scene::Entity, MeshRenderer &c) { c.lightmapIndex = kNoLightmap; });
}

core::Result<bool> applySceneLightmaps(renderer::LightmapFeature &feature, renderer::LightManager *lights, const renderer::LightmapData &data,
                                       SceneRenderSystem &system, SceneResources &resources, const LightmapGeometries &geometries,
                                       const renderer::SceneRenderer &scene, renderer::ShadowFeature *shadows)
{
    clearLightmapIndices(system);
    const LightmapContributors contributors = gatherLightmapContributors(system, resources, geometries);
    std::vector<renderer::LightmapAtlasInstance> instances;
    instances.reserve(contributors.receivers);
    for (std::size_t i = 0; i < contributors.receivers; ++i)
        instances.push_back(contributors.objects[i].instance());
    auto applied = renderer::applyLightmaps(feature, lights, data, renderer::lightmapSceneFingerprint(instances));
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
    for (std::size_t i = 0; i < contributors.receivers; ++i)
    {
        const LightmapContributor &object = contributors.objects[i];
        if (MeshRenderer *c = world.get(object.entity, system.types().mesh))
            c->lightmapIndex = static_cast<std::uint32_t>(i);
        renderer::Mesh *mesh = resources.meshes.get(object.mesh);
        if (mesh != nullptr && mesh->program() != nullptr && mesh->lightmapProgram() == nullptr && receiver != nullptr &&
            mesh->program() == receiver)
            mesh->setLightmapProgram(lightmapReceiver);
    }
    return true;
}

} // namespace orosmo::app::detail
