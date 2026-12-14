#include "Scene/valley_scene.hpp"

#include <orosmo/core/log.hpp>
#include <orosmo/renderer/culling.hpp>

#include <algorithm>
#include <string>
#include <utility>

namespace demo
{

namespace rd = orosmo::renderer;

orosmo::renderer::ShadowSettings ValleyScene::shadowSettings(rd::ShadowSettings preset)
{
    preset.maxDistance *= 1.875f;
    preset.splitLambda = 0.8f;
    preset.depthExtension = std::max(preset.depthExtension, 90.0f); // soleil rasant : les collines projettent loin
    return preset;
}

orosmo::core::Result<> ValleyScene::init(orosmo::rhi::Device &device, rd::ShadowFeature *shadows, ValleyMood mood)
{
    destroy();
    shadows_ = shadows;
    const ValleyLighting light = valleyLighting(mood);
    ValleyGeometry geometry = buildValley(mood);

    auto defaults = rd::PbrDefaults::create(device);
    if (!defaults)
    {
        return std::unexpected(defaults.error());
    }
    defaults_ = *defaults;

    struct Part
    {
        const rd::MeshBuilder *builder;
        rd::PbrParams params;
        bool unlit;
        bool caster;
    };
    rd::PbrParams matte;
    matte.metallic = 0.0f;
    matte.roughness = 0.92f;
    rd::PbrParams water = matte;
    water.roughness = 0.16f;
    water.emissive = light.waterGlow;
    rd::PbrParams glow = matte;
    glow.roughness = 0.6f;
    glow.emissive = light.glow;
    const std::array<Part, 5> parts{{{&geometry.ground, matte, false, true},
                                     {&geometry.props, matte, false, true},
                                     {&geometry.water, water, false, false},
                                     {&geometry.glow, glow, false, false},
                                     {&geometry.backdrop, matte, true, false}}};
    for (std::size_t i = 0; i < parts.size(); ++i)
    {
        const Part &part = parts[i];
        auto data = part.builder->build();
        if (!data)
        {
            destroy();
            return std::unexpected(data.error());
        }
        auto mesh = rd::Mesh::create(device, *data);
        if (!mesh)
        {
            destroy();
            return std::unexpected(mesh.error());
        }
        rd::PbrMaterialDesc desc;
        desc.name = data->name;
        desc.params = part.params;
        desc.unlit = part.unlit;
        desc.doubleSided = part.unlit; // coupole vue de l'intérieur
        auto material = rd::PbrMaterial::create(device, std::move(desc), defaults_, part.unlit ? nullptr : shadows_);
        if (!material)
        {
            destroy();
            return std::unexpected(material.error());
        }
        mesh->setMaterial(*material);
        meshes_[i] = std::move(*mesh);
        if (shadows_ != nullptr && part.caster)
        {
            rd::Aabb bounds = rd::Aabb::empty();
            for (const rd::MeshVertex &v : part.builder->vertices())
            {
                bounds.merge({v.position, v.position});
            }
            auto id = shadows_->addMeshCaster(meshes_[i], bounds, rd::CasterMobility::kStatic);
            if (!id)
            {
                destroy();
                return std::unexpected(id.error());
            }
            casters_.push_back(*id);
        }
    }

    auto lights = rd::LightManager::create(device, 16);
    if (!lights)
    {
        destroy();
        return std::unexpected(lights.error());
    }
    lights_ = std::move(*lights);
    lights_.setAmbientLight(light.ambientColor, light.ambientStrength);
    rd::Light sun = rd::directionalLight(light.toSun, light.sunColor, light.sunIntensity); // ancienne fabrique : vers la lumière
    sun.mobility = rd::LightMobility::kStatic;
    sun.shadowMode = rd::ShadowMode::kCached;
    lights_.addLight(sun);
    lights_.addLight(rd::directionalLight(glm::vec3(0.0f, 1.0f, 0.0f), light.skyFillColor, light.skyFillIntensity));
    if (light.lanternIntensity > 0.0f)
    {
        for (const glm::vec3 &p : geometry.lanterns)
        {
            lights_.addLight(rd::pointLight({.position = p, .color = light.lanternColor, .intensity = light.lanternIntensity, .range = light.lanternRange}));
        }
    }
    if (auto r = lights_.upload(); !r)
    {
        destroy();
        return r;
    }
    if (shadows_ != nullptr)
    {
        shadows_->setLights(&lights_);
    }
    LOG_INFO("Valley scene (", mood == ValleyMood::kDay ? "day" : "dusk", "): ", geometry.ground.indexCount() / 3, " ground triangles, ",
             geometry.props.indexCount() / 3, " object triangles, ", geometry.trees, " trees, ", geometry.houses, " houses, ",
             geometry.lanterns.size(), " lanterns, ", lights_.lights().size(), " lights");
    return {};
}

orosmo::core::Result<> ValleyScene::render(rd::SceneRenderer &renderer)
{
    renderer.setLights(&lights_);
    for (rd::Mesh &mesh : meshes_)
    {
        if (auto r = renderer.drawMesh(mesh); !r)
        {
            return r;
        }
    }
    return {};
}

void ValleyScene::destroy()
{
    if (shadows_ != nullptr)
    {
        for (const rd::ShadowFeature::CasterId id : casters_)
        {
            shadows_->removeCaster(id);
        }
        shadows_->setLights(nullptr);
    }
    casters_.clear();
    for (rd::Mesh &mesh : meshes_)
    {
        mesh.reset();
    }
    lights_ = rd::LightManager{};
    defaults_.reset();
    shadows_ = nullptr;
}

} // namespace demo
