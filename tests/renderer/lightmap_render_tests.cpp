// M10 L7c-6 (REN-16, A138) : rendu des lightmaps cuites (`LightmapFeature`), suite GPU « renderer/lightmap/gpu ». Sur chaque
// backend (Vulkan, OpenGL), validation à 0, une pièce (sol blanc, mur rouge, bloc bleu sans UV2, une lumière ponctuelle) :
//   - lumière Baked : le sol et le mur lisent la lightmap (pixel = albédo × `sampleLightmap`, la référence CPU), l'ombre cuite du
//     bloc est là, la lumière est éteinte en temps réel ; maillages par défaut (mesh.frag) et PBR (mesh_pbr.frag) ;
//   - lumière Mixed : la lightmap ne porte que les rebonds, le direct reste en temps réel (pixel = image du direct + albédo × lightmap) ;
//   - jamais lightmap et grille de L7 sur un même pixel : avec une grille uniforme, le sol garde la valeur de sa lightmap, le bloc
//     (sans lightmap) lit la grille ;
//   - repli : des lightmaps d'une autre scène ne sont pas chargées (un avertissement), l'image est celle d'avant ;
//   - sans lightmap demandée (plugin absent, vide, vidé, désactivé, ou aucun maillage réglé), l'image est identique à l'octet.
// Avec OROSMO_TEST_DUMP=<dossier> : images avant / après (même caméra) et coût GPU indicatif, pour le journal du site.
#include <doctest/doctest.h>

#include "renderer/lightmap_shapes.hpp"
#include "renderer/repo_paths.hpp"
#include "rhi/gpu_fixture.hpp"

#include <orosmo/core/tasks.hpp>
#include <orosmo/renderer/baked_lighting.hpp>
#include <orosmo/renderer/camera.hpp>
#include <orosmo/renderer/gi_feature.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/lightmap.hpp>
#include <orosmo/renderer/lightmap_feature.hpp>
#include <orosmo/renderer/lightmap_gpu_tracer.hpp>
#include <orosmo/renderer/material.hpp>
#include <orosmo/renderer/mesh.hpp>
#include <orosmo/renderer/mesh_builder.hpp>
#include <orosmo/renderer/pipeline_cache.hpp>
#include <orosmo/renderer/render_context.hpp>
#include <orosmo/renderer/scene_renderer.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace rd = orosmo::renderer;
namespace core = orosmo::core;

namespace
{

fs::path shaderDir() { return tests::repoRoot(__FILE__) / "shaders" / "rhi"; }

constexpr glm::vec3 kFloorColor(0.8f);
constexpr glm::vec3 kWallColor(0.8f, 0.1f, 0.1f);
constexpr glm::vec3 kBlockColor(0.2f, 0.4f, 0.9f);
constexpr glm::vec3 kLightPosition(-0.5f, 1.5f, 0.0f);
// Portée : l'atténuation du moteur ramène l'intensité à 1/256 à cette distance ; ici environ 0,7 sur le sol sous la lumière.
constexpr float kLightIntensity = 2.0f;
constexpr float kLightRange = 25.0f;

// Pièce de test : sol (objet 0) et mur rouge (objet 1) avec UV2, bloc bleu sans UV2 (il occulte et renvoie la lumière, sans
// lightmap : l'objet « dynamique »). Géométrie en espace monde (transformations identité).
struct Room
{
    Gpu gpu;
    std::uint32_t size;
    std::unique_ptr<rd::ShaderLibrary> library;
    std::unique_ptr<rd::PipelineCache> pipelines;
    std::unique_ptr<rd::SceneRenderer> renderer;
    std::optional<rd::LightManager> lights;
    std::shared_ptr<rd::PbrDefaults> defaults;
    std::array<tests::LightmapShape, 3> shapes; // sol, mur, bloc
    std::vector<std::unique_ptr<rd::Mesh>> meshes;
    rd::LightmapFeature *lightmaps = nullptr;
    rd::Camera camera;

    explicit Room(Backend backend, rd::MeshLayout layout = rd::MeshLayout::kColored, std::uint32_t side = 96)
        : gpu(backend, {side, side}), size(side)
    {
        if (!gpu.device)
        {
            return;
        }
        rd::ShaderLibraryConfig config;
        config.includeRoots = {shaderDir()};
        library = std::make_unique<rd::ShaderLibrary>(*gpu.device, config);
        pipelines = std::make_unique<rd::PipelineCache>(*gpu.device);
        renderer = tests::valueOf(rd::SceneRenderer::create(*gpu.device, *library, *pipelines, {.shaderDirectory = shaderDir()}));
        renderer->setOutputResolution(static_cast<int>(size), static_cast<int>(size));
        lights.emplace(tests::valueOf(rd::LightManager::create(*gpu.device)));
        lights->setAmbientLight(glm::vec3(1.0f), 0.0f);
        REQUIRE(lights->upload().has_value());
        renderer->setLights(&*lights);
        camera.setAspect(size, size);
        camera.setFovDegrees(60.0f);
        camera.setPosition({0.4f, 4.0f, 2.6f});
        camera.lookAt({-0.2f, 0.0f, 0.0f});

        const auto add = [&](std::size_t index, rd::MeshBuilder &builder, const glm::vec3 &color)
        {
            shapes[index] = tests::lightmapShape(builder);
            meshes.push_back(std::make_unique<rd::Mesh>(tests::valueOf(builder.create(*gpu.device))));
            if (layout == rd::MeshLayout::kPbr)
            {
                if (!defaults)
                {
                    defaults = tests::valueOf(rd::PbrDefaults::create(*gpu.device));
                }
                rd::PbrMaterialDesc desc;
                desc.name = "room." + std::to_string(index);
                desc.params.baseColorFactor = glm::vec4(color, 1.0f);
                desc.params.metallic = 0.0f;
                desc.params.roughness = 1.0f;
                desc.doubleSided = true;
                meshes.back()->setMaterial(tests::valueOf(rd::PbrMaterial::create(*gpu.device, desc, defaults)));
            }
        };
        // PBR : la couleur vient du matériau (sommets blancs) ; maillage par défaut : couleur par sommet.
        const auto colorOf = [&](const glm::vec3 &c) { return layout == rd::MeshLayout::kPbr ? glm::vec4(1.0f) : glm::vec4(c, 1.0f); };
        rd::MeshBuilder floor(layout);
        floor.enableLightmapUvs().addPlane({4.0f, 4.0f}, colorOf(kFloorColor));
        add(0, floor, kFloorColor);
        rd::MeshBuilder wall(layout);
        wall.enableLightmapUvs().addBox({0.1f, 1.0f, 2.0f}, colorOf(kWallColor), {-2.1f, 1.0f, 0.0f});
        add(1, wall, kWallColor);
        rd::MeshBuilder block(layout);
        block.addBox({0.3f, 0.3f, 0.3f}, colorOf(kBlockColor), {0.9f, 0.3f, 0.4f});
        add(2, block, kBlockColor);
    }
    ~Room() { renderer.reset(); }

    // Lumière ponctuelle de la pièce, dans le mode donné (Baked : Static + kBaked ; Mixed : Static + kNone ; Realtime : Dynamic).
    void setLight(rd::LightBakeRole role)
    {
        rd::Light light =
            rd::pointLight({.position = kLightPosition, .color = glm::vec3(1.0f), .intensity = kLightIntensity, .range = kLightRange});
        light.mobility = role == rd::LightBakeRole::kNone ? rd::LightMobility::kDynamic : rd::LightMobility::kStatic;
        light.shadowMode = role == rd::LightBakeRole::kFull ? rd::ShadowMode::kBaked : rd::ShadowMode::kNone;
        REQUIRE((rd::lightBakeRole(light.mobility, light.shadowMode) == role));
        if (lights->light(0) != nullptr)
        {
            REQUIRE(lights->setLight(0, light).has_value());
        }
        else
        {
            lights->addLight(light);
        }
        REQUIRE(lights->upload().has_value());
    }

    std::vector<rd::LightmapAtlasInstance> instances() const { return {shapes[0].instance(), shapes[1].instance()}; }

    // Cuisson des lightmaps du sol et du mur ; `ambient` : ciel uniforme.
    // M10 bis L14 : `tracer` non nul : ce traceur (GPU) à la place du traceur CPU.
    rd::LightmapData bake(rd::LightBakeRole role, const glm::vec3 &ambient = glm::vec3(0.0f), float texelsPerUnit = 8.0f,
                          std::uint32_t samples = 32, rd::LightmapTracer *tracer = nullptr) const
    {
        const std::vector<rd::LightmapAtlasInstance> baked = instances();
        rd::LightmapBakeInput input;
        input.instances = baked;
        for (std::uint32_t i = 0; i < shapes.size(); ++i)
        {
            rd::appendLightmapTriangles(input.scene, shapes[i].instance(), i, i);
        }
        input.scene.materials = {{.baseColor = kFloorColor}, {.baseColor = kWallColor}, {.baseColor = kBlockColor}};
        input.scene.lights.push_back(
            {.light =
                 rd::pointLight({.position = kLightPosition, .color = glm::vec3(1.0f), .intensity = kLightIntensity, .range = kLightRange}),
             .sourceRadius = 0.0f});
        input.scene.sky.ambient = ambient;
        input.lightRoles.assign(1, role); // pas `= {role}` : faux positif -Warray-bounds de GCC 13 sous ASan -O3
        input.settings.texelsPerUnit = texelsPerUnit;
        input.settings.directSamples = input.settings.environmentSamples = 8;
        input.settings.indirectSamples = samples;
        input.settings.bounces = 2;
        core::TaskSystem tasks(8);
        rd::CpuLightmapTracer cpu(&tasks);
        return tests::valueOf(rd::bakeLightmaps(std::move(input), tracer != nullptr ? *tracer : cpu, &tasks));
    }

    rd::LightmapFeature &addLightmaps()
    {
        auto feature = tests::valueOf(rd::LightmapFeature::create(*gpu.device));
        lightmaps = static_cast<rd::LightmapFeature *>(tests::valueOf(renderer->addFeature(std::move(feature))));
        return *lightmaps;
    }

    // Charge `data` (empreinte de la pièce) et règle la lightmap du sol et du mur.
    void load(const rd::LightmapData &data)
    {
        if (lightmaps == nullptr)
        {
            addLightmaps();
        }
        const std::vector<rd::LightmapAtlasInstance> scene = instances();
        const bool applied = tests::valueOf(rd::applyLightmaps(*lightmaps, &*lights, data, rd::lightmapSceneFingerprint(scene)));
        REQUIRE(applied);
        REQUIRE(lights->upload().has_value());
        CHECK(lightmaps->assign(*meshes[0], 0));
        CHECK(lightmaps->assign(*meshes[1], 1));
        CHECK_FALSE(lightmaps->assign(*meshes[2], 0)); // pas d'UV2
    }

    TextureHandle render(const char *name = "lightmap.output")
    {
        const TextureHandle out = gpu.target(Format::kRGBA8Unorm, {size, size}, name);
        gpu.run(
            [&](CommandEncoder &e)
            {
                REQUIRE(renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                REQUIRE(renderer->setCamera(camera).has_value());
                for (const auto &mesh : meshes)
                {
                    auto drawn = renderer->drawMesh(*mesh);
                    INFO((drawn ? std::string() : drawn.error().message));
                    REQUIRE(drawn.has_value());
                }
                auto ended = renderer->endFrame({out, Format::kRGBA8Unorm, {size, size}});
                INFO((ended ? std::string() : ended.error().message));
                REQUIRE(ended.has_value());
            });
        return out;
    }

    std::vector<std::byte> pixels(TextureHandle image) { return tests::valueOf(gpu.device->readTexture(image)); }

    // Pixel où se projette un point du monde (ligne 0 en haut, comme gi_tests.cpp).
    std::pair<int, int> pixelOf(const glm::vec3 &world) const
    {
        const glm::vec4 clip = camera.matrix() * glm::vec4(world, 1.0f);
        const glm::vec2 ndc = glm::vec2(clip) / clip.w;
        return {static_cast<int>((ndc.x * 0.5f + 0.5f) * static_cast<float>(size)),
                static_cast<int>((0.5f - ndc.y * 0.5f) * static_cast<float>(size))};
    }

    // Point du monde vu au CENTRE du pixel, sur le plan `axis` = `value` (le pixel de `pixelOf` n'est centré sur son point qu'à
    // un demi-pixel près : la référence CPU est lue au point exact du centre).
    glm::vec3 pointAt(const std::pair<int, int> &pixel, int axis, float value) const
    {
        const glm::dmat4 inverse = glm::inverse(glm::dmat4(camera.matrix()));
        const double x = 2.0 * (pixel.first + 0.5) / size - 1.0;
        const double y = 1.0 - 2.0 * (pixel.second + 0.5) / size;
        const auto unproject = [&](double depth)
        {
            const glm::dvec4 p = inverse * glm::dvec4(x, y, depth, 1.0);
            return glm::dvec3(p) / p.w;
        };
        const glm::dvec3 a = unproject(0.25), b = unproject(0.75);
        const double t = (static_cast<double>(value) - a[axis]) / (b[axis] - a[axis]);
        glm::dvec3 hit = a + (b - a) * t;
        hit[axis] = value;
        return glm::vec3(hit);
    }

    std::array<int, 3> at(TextureHandle image, const std::pair<int, int> &p)
    {
        REQUIRE(p.first >= 0);
        REQUIRE(p.first < static_cast<int>(size));
        REQUIRE(p.second >= 0);
        REQUIRE(p.second < static_cast<int>(size));
        const auto c = rgba(gpu.pixel(image, p.first, p.second));
        return {c[0], c[1], c[2]};
    }
};

// Couleur 8 bits attendue pour une radiance linéaire (cible RGBA8 UNORM, sans courbe).
std::array<int, 3> expected8(const glm::vec3 &linear)
{
    std::array<int, 3> out{};
    for (int c = 0; c < 3; ++c)
    {
        out[static_cast<std::size_t>(c)] = static_cast<int>(std::lround(std::clamp(linear[c], 0.0f, 1.0f) * 255.0f));
    }
    return out;
}

int diff(const std::array<int, 3> &a, const std::array<int, 3> &b)
{
    return std::max({std::abs(a[0] - b[0]), std::abs(a[1] - b[1]), std::abs(a[2] - b[2])});
}

// Points de contrôle : sol sous la lumière, sol près du mur rouge, sol dans l'ombre du bloc, sol dégagé au fond, face du mur.
struct Probe
{
    const char *name;
    glm::vec3 world;
    std::uint32_t object;
    int axis; // plan de la surface : 1 = sol (y = 0), 0 = mur (x = -2)
    float plane;
    glm::vec3 albedo;
};
constexpr std::array<Probe, 5> kProbes = {{
    {"floor under the light", {-0.5f, 0.0f, 0.2f}, 0, 1, 0.0f, kFloorColor},
    {"floor near the red wall", {-1.6f, 0.0f, 0.4f}, 0, 1, 0.0f, kFloorColor},
    {"floor in the shadow of the block", {1.6f, 0.0f, 0.55f}, 0, 1, 0.0f, kFloorColor},
    {"open floor at the back", {0.3f, 0.0f, -1.3f}, 0, 1, 0.0f, kFloorColor},
    {"red wall", {-2.0f, 0.8f, 0.3f}, 1, 0, -2.0f, kWallColor},
}};

} // namespace

TEST_SUITE("renderer/lightmap/gpu")
{
    TEST_CASE("M10-L7c6 Baked light: static objects read their lightmap (pixel = albedo x CPU reference), with the baked shadow; the "
              "light is off in real time; default and PBR meshes")
    {
        FOR_EACH_BACKEND(backend)
        {
            for (const rd::MeshLayout layout : {rd::MeshLayout::kColored, rd::MeshLayout::kPbr})
            {
                CAPTURE(std::string(tests::backendName(backend)));
                CAPTURE(static_cast<int>(layout));
                Room room(backend, layout);
                REQUIRE(room.gpu.device);
                room.setLight(rd::LightBakeRole::kFull);
                const rd::LightmapData data = room.bake(rd::LightBakeRole::kFull);
                room.load(data);
                CHECK((room.lights->bakedLighting() == rd::BakedLightingState::kLoaded));
                CHECK(room.lightmaps->active());
                CHECK(room.lightmaps->pageCount() == data.pageCount);
                CHECK(room.renderer->lightmapShaderDefines().back().first == "OROSMO_LIGHTMAP");
                const TextureHandle image = room.render();
                int largest = 0;
                for (const Probe &probe : kProbes)
                {
                    const auto pixel = room.pixelOf(probe.world);
                    const glm::vec3 point = room.pointAt(pixel, probe.axis, probe.plane);
                    const glm::vec3 value = rd::sampleLightmap(data, probe.object, room.shapes[probe.object].uv2At(point));
                    const auto want = expected8(probe.albedo * value);
                    const auto got = room.at(image, pixel);
                    INFO(probe.name, ": lightmap ", value.x, " ", value.y, " ", value.z, ", expected ", want[0], " ", want[1], " ", want[2],
                         ", got ", got[0], " ", got[1], " ", got[2]);
                    CHECK(diff(got, want) <= 2);
                    largest = std::max(largest, diff(got, want));
                }
                MESSAGE(std::string(tests::backendName(backend)), std::string(layout == rd::MeshLayout::kPbr ? " PBR" : " default"),
                        " meshes, Baked light: largest difference to albedo x sampleLightmap ", largest, " / 255 on ", kProbes.size(),
                        " points");
                // La lumière et l'ombre viennent bien de la lightmap : éclairé sous la lumière, sombre derrière le bloc.
                const auto lit = room.at(image, room.pixelOf(kProbes[0].world));
                const auto shadow = room.at(image, room.pixelOf(kProbes[2].world));
                const auto open = room.at(image, room.pixelOf(kProbes[3].world));
                CHECK(lit[0] > 60);
                CHECK(shadow[0] < open[0] / 2);
                // Le bloc sans UV2 ne lit pas de lightmap : lumière Baked éteinte, ni ambiante ni grille, il est noir.
                const auto block = room.at(image, room.pixelOf({0.9f, 0.6f, 0.4f}));
                CHECK(diff(block, {0, 0, 0}) == 0);
                CHECK(room.gpu.device->validationErrorCount() == 0);
            }
        }
    }

    TEST_CASE("M10-L7c6 Mixed light: the lightmap holds the bounces only, the direct light stays in real time (pixel = direct image + "
              "albedo x lightmap); a Realtime light is not in the lightmap")
    {
        FOR_EACH_BACKEND(backend)
        {
            CAPTURE(std::string(tests::backendName(backend)));
            Room room(backend);
            REQUIRE(room.gpu.device);
            room.setLight(rd::LightBakeRole::kIndirect);
            // Direct en temps réel seul (pas d'ambiante, pas de lightmap).
            const TextureHandle direct = room.render("lightmap.direct");
            const rd::LightmapData data = room.bake(rd::LightBakeRole::kIndirect);
            room.load(data);
            const TextureHandle image = room.render();
            int largest = 0;
            for (const Probe &probe : kProbes)
            {
                const auto pixel = room.pixelOf(probe.world);
                const glm::vec3 point = room.pointAt(pixel, probe.axis, probe.plane);
                const glm::vec3 value = rd::sampleLightmap(data, probe.object, room.shapes[probe.object].uv2At(point));
                const auto bounce = expected8(probe.albedo * value);
                const auto realtime = room.at(direct, pixel);
                const std::array<int, 3> want{std::min(realtime[0] + bounce[0], 255), std::min(realtime[1] + bounce[1], 255),
                                              std::min(realtime[2] + bounce[2], 255)};
                const auto got = room.at(image, pixel);
                INFO(probe.name, ": direct ", realtime[0], " ", realtime[1], " ", realtime[2], ", bounce ", bounce[0], " ", bounce[1], " ",
                     bounce[2], ", got ", got[0], " ", got[1], " ", got[2]);
                CHECK(diff(got, want) <= 3);
                largest = std::max(largest, diff(got, want));
            }
            MESSAGE(std::string(tests::backendName(backend)), " Mixed light: largest difference to direct + albedo x sampleLightmap ",
                    largest, " / 255");
            // Sous la lumière le direct domine et reste là (lumière Mixed allumée) ; la lightmap n'y ajoute que les rebonds.
            const auto pixel = room.pixelOf(kProbes[0].world);
            CHECK(room.at(direct, pixel)[0] > 60);
            CHECK(room.at(image, pixel)[0] >= room.at(direct, pixel)[0]);
            const glm::vec3 under = rd::sampleLightmap(data, 0, room.shapes[0].uv2At(room.pointAt(pixel, 1, 0.0f)));
            CHECK(under.x < 0.2f); // pas de direct dans la lightmap (il vaudrait environ 0,7)
            // Près du mur rouge, le rebond cuit est rouge.
            const glm::vec3 nearWall = rd::sampleLightmap(data, 0, room.shapes[0].uv2At({-1.8f, 0.0f, 0.0f}));
            CHECK(nearWall.x > 2.0f * nearWall.y);

            // Lumière Realtime : rien dans la lightmap (noire ici), l'image est celle du direct.
            room.setLight(rd::LightBakeRole::kNone);
            const rd::LightmapData none = room.bake(rd::LightBakeRole::kNone);
            CHECK(std::ranges::all_of(none.texels, [](std::uint16_t h) { return h == 0 || h == 0x3C00; }));
            room.load(none);
            const TextureHandle realtimeOnly = room.render("lightmap.realtime");
            CHECK(room.pixels(realtimeOnly) == room.pixels(direct));
            CHECK(room.gpu.device->validationErrorCount() == 0);
        }
    }

    TEST_CASE("M10-L7c6 never both on one pixel: with a uniform irradiance volume (L7) and an ambient light, a lightmapped object keeps "
              "its lightmap value, an object without lightmap reads the volume")
    {
        FOR_EACH_BACKEND(backend)
        {
            CAPTURE(std::string(tests::backendName(backend)));
            Room room(backend);
            REQUIRE(room.gpu.device);
            room.setLight(rd::LightBakeRole::kFull);
            const rd::LightmapData data = room.bake(rd::LightBakeRole::kFull);
            const auto floorPixel = room.pixelOf(kProbes[3].world);
            const auto blockPixel = room.pixelOf({0.9f, 0.6f, 0.4f});
            const glm::vec3 floorPoint = room.pointAt(floorPixel, 1, 0.0f);
            const auto lightmapOnly = expected8(kFloorColor * rd::sampleLightmap(data, 0, room.shapes[0].uv2At(floorPoint)));

            // 1. Ambiante seule (0,5), sans grille : la lightmap la remplace sur le sol, le bloc la garde.
            room.lights->setAmbientLight(glm::vec3(1.0f), 0.5f);
            room.load(data);
            const TextureHandle withAmbient = room.render("lightmap.ambient");
            CHECK(diff(room.at(withAmbient, floorPixel), lightmapOnly) <= 2);
            CHECK(diff(room.at(withAmbient, blockPixel), expected8(kBlockColor * 0.5f)) <= 2);

            // 2. Grille uniforme de L7 (irradiance / π = 0,5 partout), données chargées sans capture.
            rd::GiSettings settings;
            settings.dynamicUpdates = false;
            auto feature = tests::valueOf(rd::GiFeature::create(*room.gpu.device, *room.library, *room.pipelines, shaderDir(), settings));
            auto *gi = static_cast<rd::GiFeature *>(tests::valueOf(room.renderer->addFeature(std::move(feature))));
            const rd::IrradianceVolumeLayout layout = tests::valueOf(
                rd::IrradianceVolumeLayout::create({.boxMin = {-3.0f, -1.0f, -3.0f}, .boxMax = {3.0f, 3.0f, 3.0f}, .spacing = 1.5f}));
            rd::IrradianceVolumeData volume = rd::IrradianceVolumeData::empty(layout);
            std::ranges::fill(volume.irradiance, rd::ShIrradiance::uniform(glm::vec3(0.5f)));
            std::ranges::fill(volume.state, rd::kProbeValid);
            REQUIRE(gi->setVolumeData(volume).has_value());
            const TextureHandle withVolume = room.render("lightmap.volume");
            const auto floorGot = room.at(withVolume, floorPixel);
            const auto blockGot = room.at(withVolume, blockPixel);
            INFO("floor ", floorGot[0], " (lightmap alone ", lightmapOnly[0], "), block ", blockGot[0], " ", blockGot[1], " ", blockGot[2]);
            CHECK(diff(floorGot, lightmapOnly) <= 2);                  // la grille ne s'ajoute pas à la lightmap
            CHECK(diff(blockGot, expected8(kBlockColor * 0.5f)) <= 3); // l'objet sans lightmap lit la grille
            // Sans lightmap, le même sol lit la grille (albédo × 0,5) : c'est bien elle qui est écartée par la lightmap.
            room.lightmaps->clear();
            const TextureHandle volumeOnly = room.render("lightmap.volume-only");
            CHECK(diff(room.at(volumeOnly, floorPixel), expected8(kFloorColor * 0.5f)) <= 3);
            CHECK(diff(room.at(volumeOnly, floorPixel), lightmapOnly) > 30); // les deux valeurs se distinguent
            MESSAGE(std::string(tests::backendName(backend)), " floor: lightmap ", lightmapOnly[0], ", with volume and lightmap ",
                    floorGot[0], ", volume alone ", room.at(volumeOnly, floorPixel)[0], " (/ 255)");
            CHECK(room.gpu.device->validationErrorCount() == 0);
        }
    }

    TEST_CASE("M10-L7c6 fallback: lightmaps baked for another scene are not loaded (one warning, lights untouched), the image is the "
              "one without lightmaps; the right scene loads them")
    {
        FOR_EACH_BACKEND(backend)
        {
            CAPTURE(std::string(tests::backendName(backend)));
            Room room(backend);
            REQUIRE(room.gpu.device);
            room.setLight(rd::LightBakeRole::kFull);
            const TextureHandle before = room.render("lightmap.before"); // Baked sans données : repli en temps réel
            const rd::LightmapData data = room.bake(rd::LightBakeRole::kFull);
            rd::LightmapFeature &feature = room.addLightmaps();

            // La scène a changé depuis la cuisson : le mur a bougé de 5 cm.
            std::vector<rd::LightmapAtlasInstance> moved = room.instances();
            moved[1].transform[3].x += 0.05f;
            const rd::LightmapSceneFingerprint other = rd::lightmapSceneFingerprint(moved);
            CHECK_FALSE(tests::valueOf(rd::applyLightmaps(feature, &*room.lights, data, other)));
            CHECK(feature.mismatchWarned());
            CHECK_FALSE(feature.hasData());
            CHECK((room.lights->bakedLighting() == rd::BakedLightingState::kNone)); // les Baked restent en temps réel
            CHECK_FALSE(feature.assign(*room.meshes[0], 0));
            CHECK(room.renderer->lightmapShaderDefines().empty());
            CHECK_FALSE(tests::valueOf(rd::applyLightmaps(feature, &*room.lights, data, other))); // pas de second avertissement
            const TextureHandle fallback = room.render("lightmap.fallback");
            CHECK(room.pixels(fallback) == room.pixels(before));

            // Des lightmaps déjà chargées sont retirées par un repli.
            room.load(data);
            CHECK(feature.hasData());
            CHECK_FALSE(tests::valueOf(rd::applyLightmaps(feature, nullptr, data, other)));
            CHECK_FALSE(feature.hasData());

            // Données incohérentes : refusées.
            rd::LightmapData broken = data;
            broken.objects[0].page = broken.pageCount;
            CHECK((tests::errorOf(rd::applyLightmaps(feature, nullptr, broken, rd::lightmapSceneFingerprint(room.instances()))) ==
                   ErrorCode::kInvalidArgument));
            CHECK((tests::errorOf(feature.setData(broken)) == ErrorCode::kInvalidArgument));
            CHECK(room.gpu.device->validationErrorCount() == 0);
        }
    }

    TEST_CASE("M10-L7c6 without lightmaps the image does not change by one byte: no plugin, empty plugin, data loaded but no mesh set, "
              "plugin disabled, data cleared")
    {
        FOR_EACH_BACKEND(backend)
        {
            CAPTURE(std::string(tests::backendName(backend)));
            Room room(backend);
            REQUIRE(room.gpu.device);
            room.setLight(rd::LightBakeRole::kIndirect); // Mixed : éclaire en temps réel avec ou sans données
            room.lights->setAmbientLight(glm::vec3(0.6f, 0.7f, 1.0f), 0.3f);
            REQUIRE(room.lights->upload().has_value());
            const std::vector<std::byte> reference = room.pixels(room.render("lightmap.reference"));
            const std::size_t pipelinesBefore = room.pipelines->size();

            rd::LightmapFeature &feature = room.addLightmaps();
            CHECK_FALSE(feature.active());
            CHECK(room.renderer->lightmapShaderDefines().empty());
            CHECK(room.pixels(room.render("lightmap.empty")) == reference);
            CHECK(room.pipelines->size() == pipelinesBefore); // aucun programme ni pipeline de plus

            // Données chargées, aucun maillage réglé : personne ne les lit.
            const rd::LightmapData data = room.bake(rd::LightBakeRole::kIndirect, glm::vec3(0.0f), 4.0f, 8);
            REQUIRE(feature.setData(data).has_value());
            CHECK(feature.active());
            CHECK(room.pixels(room.render("lightmap.unassigned")) == reference);
            CHECK(room.pipelines->size() == pipelinesBefore);

            // Maillages réglés puis plugin désactivé ; puis données retirées.
            CHECK(feature.assign(*room.meshes[0], 0));
            CHECK(feature.assign(*room.meshes[1], 1));
            const std::vector<std::byte> lightmapped = room.pixels(room.render("lightmap.assigned"));
            CHECK(lightmapped != reference);
            feature.setEnabled(false);
            CHECK(room.pixels(room.render("lightmap.disabled")) == reference);
            feature.setEnabled(true);
            CHECK(room.pixels(room.render("lightmap.enabled")) == lightmapped);
            feature.clear();
            CHECK(room.pixels(room.render("lightmap.cleared")) == reference);
            // Un maillage sans UV2 réglé à la main ne lit rien non plus ; une page hors bornes retire la lightmap.
            REQUIRE(feature.setData(data).has_value());
            room.meshes[0]->clearLightmap();
            room.meshes[1]->clearLightmap();
            room.meshes[2]->setLightmap(0, {1.0f, 1.0f, 0.0f, 0.0f});
            CHECK(room.meshes[2]->hasLightmap());
            CHECK(room.pixels(room.render("lightmap.no-uv2")) == reference);
            room.meshes[2]->setLightmap(rd::Mesh::kMaxLightmapPages, {1.0f, 1.0f, 0.0f, 0.0f});
            CHECK_FALSE(room.meshes[2]->hasLightmap());
            room.renderer->removeFeature(rd::LightmapFeature::kName);
            CHECK(room.pixels(room.render("lightmap.removed")) == reference);
            CHECK(room.gpu.device->validationErrorCount() == 0);
        }
    }

    TEST_CASE("M10-L7c6 OGBL v2 file to screen: lightmaps saved, reloaded and rendered give the same image; images and GPU cost with "
              "OROSMO_TEST_DUMP")
    {
        FOR_EACH_BACKEND(backend)
        {
            CAPTURE(std::string(tests::backendName(backend)));
            const char *folder = std::getenv("OROSMO_TEST_DUMP");
            const std::uint32_t side = folder != nullptr ? 512 : 96;
            Room room(backend, rd::MeshLayout::kColored, side);
            REQUIRE(room.gpu.device);
            room.setLight(rd::LightBakeRole::kFull);
            const std::string tag(tests::backendName(backend));
            const TextureHandle before = room.render("lightmap.realtime"); // sans données : lumière Baked en temps réel, sans ombre
            const auto started = std::chrono::steady_clock::now();
            rd::BakedLighting baked;
            baked.lightmaps = folder != nullptr ? room.bake(rd::LightBakeRole::kFull, glm::vec3(0.02f, 0.025f, 0.035f), 24.0f, 128)
                                                : room.bake(rd::LightBakeRole::kFull);
            const double bakeMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
            const fs::path file = fs::temp_directory_path() / ("orosmo_l7c6_room_" + tag + ".oglight");
            REQUIRE(rd::saveBakedLighting(file, baked).has_value());
            const std::uintmax_t fileSize = fs::file_size(file);
            const rd::BakedLighting loaded = tests::valueOf(rd::loadBakedLighting(file));
            std::error_code ec;
            fs::remove(file, ec);
            REQUIRE(loaded.lightmaps.has_value());
            CHECK(loaded.lightmaps->texels == baked.lightmaps->texels);
            CHECK(rd::encodeBakedLighting(loaded) == rd::encodeBakedLighting(baked));

            room.load(*baked.lightmaps);
            const std::vector<std::byte> direct = room.pixels(room.render("lightmap.memory"));
            room.lightmaps->clear();
            room.load(*loaded.lightmaps);
            const TextureHandle after = room.render("lightmap.file");
            CHECK(room.pixels(after) == direct);
            MESSAGE(tag, ": ", baked.lightmaps->pageCount, " page(s) of ", baked.lightmaps->pageSize, " texels, file ", fileSize,
                    " bytes, bake ", bakeMs, " ms (8 threads, loaded machine: indicative)");
            if (folder != nullptr)
            {
                const fs::path dir(folder);
                (void)rd::savePng(*room.gpu.device, before, dir / ("m10-l7c6-avant-temps-reel-" + tag + ".png"));
                (void)rd::savePng(*room.gpu.device, after, dir / ("m10-l7c6-apres-lightmaps-" + tag + ".png"));
                // Coût indicatif : images rendues à la suite, avec et sans lightmaps (GPU partagé : ordre de grandeur seulement).
                const auto time = [&](int frames)
                {
                    const TextureHandle out = room.render("lightmap.cost"); // pipelines faits
                    (void)room.pixels(out);
                    const auto t0 = std::chrono::steady_clock::now();
                    TextureHandle last = out;
                    for (int i = 0; i < frames; ++i)
                    {
                        last = room.render("lightmap.cost");
                    }
                    (void)room.pixels(last); // attend le GPU
                    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / frames;
                };
                const double withLightmaps = time(200);
                room.lightmaps->clear();
                room.lights->setBakedLighting(rd::BakedLightingState::kNone);
                REQUIRE(room.lights->upload().has_value());
                const double realtime = time(200);
                MESSAGE(tag, " ", side, " x ", side, ": ", withLightmaps, " ms per frame with lightmaps (Baked light off), ", realtime,
                        " ms with the same light in real time and no lightmap");
            }
            CHECK(room.gpu.device->validationErrorCount() == 0);
        }
    }
    TEST_CASE("M10bis-L14 lightmaps baked on the GPU (GpuLightmapTracer) render like the CPU bake: same atlas, texels and image within a "
              "measured gap; Baked and Mixed lights")
    {
        FOR_EACH_BACKEND(backend)
        {
            CAPTURE(std::string(tests::backendName(backend)));
            Room room(backend);
            REQUIRE(room.gpu.device);
            // Règle 11 (revue de la PR #152) : le traceur GPU n'est attendu que si `Capabilities` le permet.
            if (!rd::gpuLightmapperSupported(room.gpu.device->capabilities()))
            {
                CHECK(rd::chooseLightmapper(rd::Lightmapper::kGpu, &room.gpu.device->capabilities()) == rd::Lightmapper::kCpu);
                MESSAGE("GPU lightmapper not supported by this device: GPU bake not compared");
                continue;
            }
            rd::RenderContext context(*room.gpu.device, *room.library, *room.pipelines, shaderDir());
            auto created = rd::GpuLightmapTracer::create(context);
            REQUIRE(created.has_value());
            rd::GpuLightmapTracer &tracer = **created;
            for (const rd::LightBakeRole role : {rd::LightBakeRole::kFull, rd::LightBakeRole::kIndirect})
            {
                CAPTURE(static_cast<int>(role));
                room.setLight(role);
                const rd::LightmapData cpu = room.bake(role, glm::vec3(0.05f), 8.0f, 64);
                const rd::LightmapData gpuData = room.bake(role, glm::vec3(0.05f), 8.0f, 64, &tracer);
                // Même atlas (le traceur ne le change pas) ; texels à un écart près (demi-flottants, après débruitage et dilatation).
                REQUIRE(gpuData.pageSize == cpu.pageSize);
                REQUIRE(gpuData.pageCount == cpu.pageCount);
                REQUIRE(gpuData.texels.size() == cpu.texels.size());
                CHECK(gpuData.objects.size() == cpu.objects.size());
                double sumCpu = 0.0, sumGpu = 0.0, sumDiff = 0.0;
                std::size_t lit = 0, far = 0;
                for (std::size_t i = 0; i < cpu.texels.size(); ++i)
                {
                    const double a = rd::lightmapHalfValue(cpu.texels[i]);
                    const double b = rd::lightmapHalfValue(gpuData.texels[i]);
                    sumCpu += a;
                    sumGpu += b;
                    sumDiff += std::abs(a - b);
                    if (a > 0.01)
                    {
                        ++lit;
                        far += std::abs(a - b) > 0.02 * a + 0.002 ? 1u : 0u;
                    }
                }
                MESSAGE(std::string(tests::backendName(backend)), role == rd::LightBakeRole::kFull ? " Baked" : " Mixed",
                        " light: texel sum CPU ", sumCpu, ", GPU ", sumGpu, ", mean |difference| ",
                        sumDiff / static_cast<double>(cpu.texels.size()), ", ", far, " / ", lit, " lit channels off by more than 2 %");
                // Mesuré (Intel Arc, Mesa 26.1.6 ; OpenGL et Vulkan) : mêmes texels à 2e-9 près en moyenne, aucun canal à plus de
                // 2 %, images identiques. Seuils : un chemin qui diverge sur un autre GPU (G1180) touche quelques texels.
                CHECK(sumGpu == doctest::Approx(sumCpu).epsilon(1e-3));
                CHECK(static_cast<double>(far) <= 0.005 * static_cast<double>(lit));
                // Images : la même pièce, cuite par l'un puis par l'autre.
                room.load(cpu);
                const auto cpuImage = room.pixels(room.render("lightmap.cpu"));
                room.load(gpuData);
                const auto gpuImage = room.pixels(room.render("lightmap.gpu"));
                REQUIRE(cpuImage.size() == gpuImage.size());
                int largest = 0;
                std::size_t off = 0;
                for (std::size_t i = 0; i < cpuImage.size(); ++i)
                {
                    const int d = std::abs(static_cast<int>(cpuImage[i]) - static_cast<int>(gpuImage[i]));
                    largest = std::max(largest, d);
                    off += d > 2 ? 1u : 0u;
                }
                MESSAGE(std::string(tests::backendName(backend)), " image CPU bake vs GPU bake: largest difference ", largest, " / 255, ",
                        off, " channels above 2");
                CHECK(largest <= 4);
                CHECK(off <= cpuImage.size() / 500);
            }
            room.gpu->waitIdle();
            room.gpu.expectNoValidationErrors();
        }
    }
}
