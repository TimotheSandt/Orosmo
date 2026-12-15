// M10 L7c-8 (REN-16, G1071) : lightmaps des modèles glTF dans l'API simple. `ModelDesc::generateLightmapUvs` (UV2 générées à la
// lecture), `Entity::setContributeGI` sur un modèle statique : chaque dessin du modèle (nœud × primitive) entre dans la cuisson
// et reçoit sa place ; deux entités du même modèle (même `RenderModel` partagé compris) ont chacune les leurs ; un modèle animé
// est refusé ; sans UV2 il cache et renvoie la lumière sans lightmap ; sans `setContributeGI`, rien ne change.
// Suite : « app/simple/gpu » (headless, OpenGL et Vulkan, validation à 0).
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/result_support.hpp"
#include "support/temp_dir.hpp"
#include "support/test_support.hpp"

#include <orosmo/assets/asset_build.hpp>
#include <orosmo/assets/lightmap_uv.hpp>
#include <orosmo/assets/model.hpp>
#include <orosmo/core/log.hpp>
#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>
#include <orosmo/renderer/baked_lighting.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/lightmap_feature.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

using namespace oro;
namespace app = orosmo::app;
namespace as = orosmo::assets;
namespace rhi = orosmo::rhi;
namespace rd = orosmo::renderer;
namespace fs = std::filesystem;

namespace
{

struct StepsLm8
{
    std::function<void(Scene &)> start;
    std::vector<Entity> made; // ce que la scène a fait, pour le test
};

struct ProbeLm8 : Scene
{
    void start() override
    {
        if (data<StepsLm8>().start)
            data<StepsLm8>().start(*this);
    }
    using Scene::ambientLight;
    using Scene::bakedLighting;
    using Scene::cube;
    using Scene::data;
    using Scene::group;
    using Scene::irradianceVolume;
    using Scene::lightmapResolution;
    using Scene::model;
    using Scene::object;
    using Scene::placeCamera;
    using Scene::plane;
    using Scene::sunLight;
};

app::ApplicationSettings settingsLm8(rhi::Backend backend, const orosmo::core::IClock *clock, bool bake)
{
    app::ApplicationSettings s;
    s.title = "m10-l7c8 test";
    s.width = 96;
    s.height = 96;
    s.backend = backend;
    s.backendFallback = false;
    s.headless = true;
    s.resourceDirectory = tests::repoRoot(__FILE__) / "res";
    s.shaderDirectory = tests::repoRoot(__FILE__) / "shaders" / "rhi";
    s.ui = false;
    s.frames = bake ? 0 : 100000;
    s.clock = clock;
    s.maxFrameDelta = std::chrono::seconds(2);
    s.bakeLighting = bake;
    return s;
}

struct DrivenLm8
{
    orosmo::core::ManualClock clock;
    Game game;
    std::unique_ptr<app::Application> application;

    DrivenLm8(rhi::Backend backend, bool bake) : game(settingsLm8(backend, &clock, bake)) { game.addScene<ProbeLm8>("probe"); }
    ~DrivenLm8() { game.detach(); }
    DrivenLm8(const DrivenLm8 &) = delete;
    DrivenLm8 &operator=(const DrivenLm8 &) = delete;

    StepsLm8 &steps() { return game.data<StepsLm8>(); }
    void start()
    {
        auto created = app::Application::create(game.settings());
        INFO((created ? std::string() : created.error().message));
        REQUIRE(created.has_value());
        application = std::move(*created);
        auto attached = game.attach(*application, "probe");
        INFO((attached ? std::string() : attached.error().message));
        REQUIRE(attached.has_value());
    }
    bool step()
    {
        clock.advance(std::chrono::microseconds(16667));
        auto frame = application->frame();
        INFO((frame ? std::string() : frame.error().message));
        REQUIRE(frame.has_value());
        return *frame;
    }
    rd::Image picture(int frames = 3)
    {
        for (int i = 0; i < frames; ++i)
            step();
        auto image = application->readOutput();
        REQUIRE(image.has_value());
        return *image;
    }
    app::AnimatedModelComponent *component(const Entity &entity) const
    {
        return application->world().get(entity, application->components().animatedModel);
    }
    std::vector<std::uint32_t> places(const Entity &entity) const
    {
        const std::span<const std::uint32_t> placed = application->sceneSystem().modelLightmaps(entity);
        return {placed.begin(), placed.end()};
    }
};

void quickLightmaps8(Game &game)
{
    rd::LightmapSettings &s = game.lightmapSettings();
    s.texelsPerUnit = 4.0f;
    s.directSamples = s.indirectSamples = s.environmentSamples = 16;
    s.bounces = 1;
}

fs::path fileFor8(rhi::Backend backend, const char *name)
{
    return fs::temp_directory_path() / "orosmo_l7c8_simple" / (std::string(rhi::toString(backend)) + "_" + name + ".oglight");
}

std::vector<char> bytesOf8(const fs::path &file)
{
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// Programme lancé avec --bake-lighting : il tourne jusqu'à l'écriture du fichier, puis s'arrête.
// `configure` : réglages du jeu avant le démarrage (M10 bis, G1090 : fichiers d'objet lus des sources ou compilés).
void bakeWith8(rhi::Backend backend, const std::function<void(Scene &)> &scene, const fs::path &file, bool shadows = false,
               const std::function<void(Game &)> &configure = {})
{
    std::error_code ec;
    fs::remove(file, ec);
    DrivenLm8 d(backend, true);
    if (configure)
        configure(d.game);
    d.game.enableBakedLighting();
    if (shadows)
        d.game.enableShadows();
    quickLightmaps8(d.game);
    d.steps().start = scene;
    d.start();
    int frames = 0;
    while (d.step() && frames < 300)
        ++frames;
    INFO("frames ", frames);
    CHECK(frames < 300);
    CHECK_FALSE(d.application->bakingLighting());
    CHECK(fs::is_regular_file(file));
    CHECK(d.application->device().validationErrorCount() == 0);
    CHECK(d.game.error().empty());
}

// Une dalle horizontale (normale +y) de `size` mètres de côté, centrée, 4 sommets, sans TEXCOORD_1.
as::MeshPrimitive slab(float size)
{
    const float h = size * 0.5f;
    as::MeshPrimitive p;
    p.positions = {{-h, 0.0f, -h}, {h, 0.0f, -h}, {h, 0.0f, h}, {-h, 0.0f, h}};
    p.normals.assign(4, {0.0f, 1.0f, 0.0f});
    p.uv0 = {{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}};
    p.indices = {0, 2, 1, 0, 3, 2};
    p.material = 0;
    p.boundsMin = {-h, 0.0f, -h};
    p.boundsMax = {h, 0.0f, h};
    return p;
}

// Un modèle statique : une dalle grise (albédo 0,5, sans métal) dessinée par `offsets.size()` nœuds (la même primitive).
as::Model slabModel(float size, const std::vector<Vec3> &offsets = {Vec3{0.0f}})
{
    as::Model m;
    as::MeshData mesh;
    mesh.name = "slab";
    mesh.primitives.push_back(slab(size));
    m.meshes.push_back(std::move(mesh));
    as::MaterialData material;
    material.name = "grey";
    material.baseColorFactor = {0.5f, 0.5f, 0.5f, 1.0f};
    material.metallicFactor = 0.0f;
    material.roughnessFactor = 1.0f;
    m.materials.push_back(material);
    as::SceneData scene;
    for (const Vec3 &offset : offsets)
    {
        as::NodeData node;
        node.name = "n" + std::to_string(m.nodes.size());
        node.mesh = 0;
        node.translation = offset;
        scene.roots.push_back(static_cast<int>(m.nodes.size()));
        m.nodes.push_back(node);
    }
    m.scenes.push_back(scene);
    m.defaultScene = 0;
    return m;
}

// La dalle précédée d'une primitive dont tous les triangles sont dégénérés (sommets alignés, comme dans certains exports glTF) :
// le dépliage la refuse (sans UV2, un avertissement), la dalle qui suit a les siennes.
as::Model slabAfterDegenerate(float size)
{
    as::Model m = slabModel(size);
    as::MeshPrimitive flat = slab(size);
    for (Vec3 &p : flat.positions)
        p.z = 0.0f;
    m.meshes[0].primitives.insert(m.meshes[0].primitives.begin(), flat);
    return m;
}

std::size_t refusedWarnings8()
{
    std::size_t count = 0;
    for (const orosmo::core::Logger::Record &record : orosmo::core::Logger::RecordsSince(0))
        if (record.message.find("left without lightmap UVs") != std::string::npos &&
            record.message.find("mesh 0, primitive 0") != std::string::npos)
            count += record.repetition;
    return count;
}

// Une caisse glTF : un pavé fermé de 24 sommets (normales par face), sans TEXCOORD_1, d'une couleur.
as::Model crateModel(const Vec3 &half, const glm::vec4 &color)
{
    as::Model m;
    as::MeshPrimitive p;
    const Vec3 normals[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (const Vec3 &n : normals)
    {
        const Vec3 u = std::abs(n.y) > 0.5f ? Vec3{1.0f, 0.0f, 0.0f} : Vec3{0.0f, 1.0f, 0.0f};
        const Vec3 v = glm::cross(n, u);
        const auto base = static_cast<std::uint32_t>(p.positions.size());
        for (const glm::vec2 corner : {glm::vec2{-1, -1}, glm::vec2{1, -1}, glm::vec2{1, 1}, glm::vec2{-1, 1}})
        {
            p.positions.push_back((n + u * corner.x + v * corner.y) * half);
            p.normals.push_back(n);
            p.uv0.push_back((corner + 1.0f) * 0.5f);
        }
        for (const std::uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u})
            p.indices.push_back(base + i);
    }
    p.material = 0;
    p.boundsMin = -half;
    p.boundsMax = half;
    as::MeshData mesh;
    mesh.name = "crate";
    mesh.primitives.push_back(std::move(p));
    m.meshes.push_back(std::move(mesh));
    as::MaterialData material;
    material.name = "paint";
    material.baseColorFactor = color;
    material.metallicFactor = 0.0f;
    material.roughnessFactor = 1.0f;
    m.materials.push_back(material);
    as::NodeData node;
    node.name = "crate";
    node.mesh = 0;
    m.nodes.push_back(node);
    as::SceneData scene;
    scene.roots = {0};
    m.scenes.push_back(scene);
    m.defaultScene = 0;
    return m;
}

// Un modèle « animé » : la même dalle avec une animation de son nœud.
as::Model movingSlab()
{
    as::Model m = slabModel(2.0f);
    as::AnimationData clip;
    clip.name = "rise";
    as::AnimationChannel channel;
    channel.node = 0;
    channel.times = {0.0f, 1.0f};
    channel.values = {0, 0, 0, 0, 1, 0};
    clip.channels.push_back(channel);
    clip.duration = 1.0f;
    m.animations.push_back(clip);
    return m;
}

// Centre de la dalle dans ses UV2 générées (les mêmes que celles du moteur : `generateModelLightmapUvs` est déterministe).
glm::vec2 slabCentreUv(float size)
{
    as::Model m = slabModel(size);
    REQUIRE(as::generateModelLightmapUvs(m).has_value());
    const as::MeshPrimitive &p = m.meshes[0].primitives[0];
    REQUIRE(p.uv1.size() == p.positions.size());
    glm::vec2 low(1.0f), high(0.0f);
    for (const glm::vec2 &uv : p.uv1)
    {
        low = glm::min(low, uv);
        high = glm::max(high, uv);
    }
    return (low + high) * 0.5f;
}

int pixelAt(const rd::Image &image, std::uint32_t x, std::uint32_t y, int channel = 1)
{
    return image.rgba[(static_cast<std::size_t>(y) * image.width + x) * 4 + static_cast<std::size_t>(channel)];
}

int centrePixel8(const rd::Image &image) { return pixelAt(image, image.width / 2, image.height / 2); }

int largestDifference8(const rd::Image &a, const rd::Image &b)
{
    REQUIRE(a.rgba.size() == b.rgba.size());
    int largest = 0;
    for (std::size_t i = 0; i < a.rgba.size(); ++i)
        largest = std::max(largest, std::abs(static_cast<int>(a.rgba[i]) - static_cast<int>(b.rgba[i])));
    return largest;
}

// Un sol qui est un MODÈLE (dalle de 30 m) vu d'en haut, qui contribue ; un soleil Baked tombant droit (n·l = 1) ; sans ambiante.
void litSlab(Scene &scene, const std::string &file, bool contribute = true)
{
    ProbeLm8 &s = static_cast<ProbeLm8 &>(scene);
    const Entity floor = s.model(slabModel(30.0f), {.generateLightmapUvs = true});
    if (contribute)
        floor.setContributeGI();
    s.data<StepsLm8>().made.push_back(floor);
    s.sunLight({0.0f, -1.0f, 0.0f}, Color::white, 0.8f).setLightMode(LightMode::Baked);
    s.ambientLight(0.0f);
    s.placeCamera({0.0f, 6.0f, 0.01f}, {0.0f, 0.0f, 0.0f});
    s.bakedLighting(file);
}

// M10 bis (G1090) : la même dalle, décrite par un fichier d'objet (`props/floor.object.json`, clé `generateLightmapUvs`).
void litObjectSlab(Scene &scene, const std::string &file)
{
    ProbeLm8 &s = static_cast<ProbeLm8 &>(scene);
    const Entity floor = s.object("props/floor");
    floor.setContributeGI();
    s.data<StepsLm8>().made.push_back(floor);
    s.sunLight({0.0f, -1.0f, 0.0f}, Color::white, 0.8f).setLightMode(LightMode::Baked);
    s.ambientLight(0.0f);
    s.placeCamera({0.0f, 6.0f, 0.01f}, {0.0f, 0.0f, 0.0f});
    s.bakedLighting(file);
}

std::size_t warnings8(std::uint64_t after, const std::string &text)
{
    std::size_t count = 0;
    for (const orosmo::core::Logger::Record &record : orosmo::core::Logger::RecordsSince(after))
        if (record.message.find(text) != std::string::npos)
            count += record.repetition;
    return count;
}

// La référence : la même dalle, éclairée par une ambiante blanche de l'intensité du soleil, sans lightmap.
void ambientSlab(Scene &scene)
{
    ProbeLm8 &s = static_cast<ProbeLm8 &>(scene);
    s.model(slabModel(30.0f));
    s.ambientLight(0.8f);
    s.placeCamera({0.0f, 6.0f, 0.01f}, {0.0f, 0.0f, 0.0f});
}

// Deux entités du même fichier (deux dalles de 2 m par modèle : deux nœuds de la même primitive), l'une à plat à gauche, l'autre
// inclinée de 60° à droite : le soleil vertical leur donne 0,8 et 0,8 × cos 60° = 0,4.
void twoModels(Scene &scene, const std::string &file, DrivenLm8 *shareIn = nullptr)
{
    ProbeLm8 &s = static_cast<ProbeLm8 &>(scene);
    StepsLm8 &steps = s.data<StepsLm8>();
    const as::Model data = slabModel(2.0f, {Vec3{0.0f, 0.0f, -1.5f}, Vec3{0.0f, 0.0f, 1.5f}});
    const Entity flat = s.model(data, {.position = {-2.0f, 0.0f, 0.0f}, .generateLightmapUvs = true});
    const Entity tilted = s.model(data, {.position = {2.0f, 0.0f, 0.0f}, .generateLightmapUvs = true});
    tilted.setRotation({0.0f, 0.0f, 60.0f});
    if (shareIn != nullptr) // the two entities draw the SAME model of the application (one `RenderModel`, shared)
        shareIn->component(tilted)->model = shareIn->component(flat)->model;
    flat.setContributeGI();
    tilted.setContributeGI();
    steps.made = {flat, tilted};
    s.sunLight({0.0f, -1.0f, 0.0f}, Color::white, 0.8f).setLightMode(LightMode::Baked);
    s.ambientLight(0.0f);
    s.placeCamera({0.0f, 9.0f, 0.01f}, {0.0f, 0.0f, 0.0f});
    s.bakedLighting(file);
}

} // namespace

// L'atelier de L7c-7 avec un modèle : une caisse glTF posée devant l'établi. `lightmapped` : la caisse contribue.
void workshopWithModel(Scene &scene, const std::string &file, bool lightmapped)
{
    ProbeLm8 &s = static_cast<ProbeLm8 &>(scene);
    s.plane({.size = {6.0f, 1.0f, 6.0f}, .color = Color::white}).setContributeGI();
    s.cube({.position = {-1.2f, 1.0f, 0.0f}, .size = {0.4f, 2.0f, 5.0f}, .color = Color::orange}).setContributeGI();
    s.cube({.position = {0.6f, 0.4f, 0.3f}, .size = {1.2f, 0.8f, 0.8f}, .color = Color::blue}).setContributeGI();
    const Entity crate = s.model(crateModel({0.35f, 0.35f, 0.35f}, {0.75f, 0.6f, 0.35f, 1.0f}),
                                 {.position = {0.2f, 0.35f, 1.6f}, .generateLightmapUvs = true});
    crate.setRotation({0.0f, 25.0f, 0.0f});
    if (lightmapped)
        crate.setContributeGI();
    s.sunLight({0.5f, -1.0f, -0.3f}).setLightMode(LightMode::Baked);
    s.ambientLight(0.15f);
    s.placeCamera({2.0f, 3.0f, 3.5f}, {-0.2f, 0.3f, 0.0f});
    s.lightmapResolution(16.0f);
    s.bakedLighting(file);
}

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("M10-L7c8 a model that contributes : its lightmap is baked into the file (OGBL v2, one place per draw) ; loaded, it "
              "reads it : the expected pixel, with and without shadows ; switched off, black")
    {
        REQUIRE_GPU_ALLOWED();
        const glm::vec2 centre = slabCentreUv(30.0f);
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            for (const bool shadows : {false, true})
            {
                CAPTURE(shadows);
                const fs::path file = fileFor8(backend, shadows ? "slab_shadows" : "slab");
                bakeWith8(backend, [file](Scene &s) { litSlab(s, file.string()); }, file, shadows);
                auto data = rd::loadBakedLighting(file);
                REQUIRE(data.has_value());
                CHECK_FALSE(data->volume.has_value());
                REQUIRE(data->lightmaps.has_value());
                CHECK(data->lightmaps->objects.size() == 1);
                CHECK(data->lightmaps->fingerprint.objects.size() == 1);
                CHECK(data->lightmaps->fingerprint.objects.at(0).vertexCount == 4);
                CHECK(data->lightmaps->fingerprint.objects.at(0).indexCount == 6);
                // The texel at the centre of the slab : the sun, straight down, n·l = 1.
                const float baked = rd::sampleLightmap(*data->lightmaps, 0, centre).g;
                CHECK(baked == doctest::Approx(0.8f).epsilon(0.01));

                rd::Image reference;
                {
                    DrivenLm8 d(backend, false);
                    if (shadows)
                        d.game.enableShadows();
                    d.steps().start = [](Scene &s) { ambientSlab(s); };
                    d.start();
                    reference = d.picture();
                }
                DrivenLm8 d(backend, false);
                d.game.enableBakedLighting();
                if (shadows)
                    d.game.enableShadows();
                d.steps().start = [file](Scene &s) { litSlab(s, file.string()); };
                d.start();
                const rd::Image read = d.picture();
                rd::LightmapFeature *lightmaps = d.application->lightmaps();
                REQUIRE(lightmaps != nullptr);
                CHECK(lightmaps->active());
                CHECK((d.application->sceneSystem().lights().bakedLighting() == rd::BakedLightingState::kLoaded));
                const Entity floor = d.steps().made.at(0);
                CHECK(floor.contributeGI());
                CHECK(d.places(floor) == std::vector<std::uint32_t>{0});
                INFO("read " << centrePixel8(read) << ", reference " << centrePixel8(reference));
                CHECK(centrePixel8(reference) > 60);
                CHECK(std::abs(centrePixel8(read) - centrePixel8(reference)) <= 2);
                CHECK(largestDifference8(read, reference) <= 3);
                // Lightmaps off : the Baked sun no longer lights in real time, no ambient : black.
                lightmaps->setEnabled(false);
                CHECK(centrePixel8(d.picture()) <= 3);
                CHECK(d.application->device().validationErrorCount() == 0);
                CHECK(d.game.error().empty());
            }
            std::error_code ec;
            fs::remove_all(fileFor8(backend, "x").parent_path(), ec);
        }
    }

    TEST_CASE("M10-L7c8 two objects of the same model at two places : one place per (object, draw), a different light on each ; the "
              "same bytes at two bakes ; the same with ONE model of the application drawn by the two objects")
    {
        REQUIRE_GPU_ALLOWED();
        const glm::vec2 centre = slabCentreUv(2.0f);
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            for (const bool shared : {false, true})
            {
                CAPTURE(shared);
                const fs::path first = fileFor8(backend, shared ? "two_shared1" : "two1");
                const fs::path second = fileFor8(backend, shared ? "two_shared2" : "two2");
                const auto bake = [&](const fs::path &file)
                {
                    std::error_code ec;
                    fs::remove(file, ec);
                    DrivenLm8 d(backend, true);
                    d.game.enableBakedLighting();
                    quickLightmaps8(d.game);
                    d.game.lightmapSettings().texelsPerUnit = 8.0f;
                    d.steps().start = [&d, file, shared](Scene &s) { twoModels(s, file.string(), shared ? &d : nullptr); };
                    d.start();
                    int frames = 0;
                    while (d.step() && frames < 300)
                        ++frames;
                    CHECK(frames < 300);
                    CHECK(fs::is_regular_file(file));
                    CHECK(d.application->device().validationErrorCount() == 0);
                    CHECK(d.game.error().empty());
                };
                bake(first);
                bake(second);
                const std::vector<char> bytes = bytesOf8(first);
                CHECK(bytes.size() > 1000);
                CHECK(bytes == bytesOf8(second)); // déterminisme (règle 9), ordre stable (G1070)
                auto data = rd::loadBakedLighting(first);
                REQUIRE(data.has_value());
                REQUIRE(data->lightmaps.has_value());
                const rd::LightmapData &lightmaps = *data->lightmaps;
                REQUIRE(lightmaps.objects.size() == 4); // two objects × two draws (two nodes of the same primitive)
                std::set<std::tuple<std::uint32_t, float, float>> corners;
                for (const rd::LightmapObject &object : lightmaps.objects)
                    corners.emplace(object.page, object.scaleOffset.z, object.scaleOffset.w);
                CHECK(corners.size() == 4); // four different places

                DrivenLm8 d(backend, false);
                d.game.enableBakedLighting();
                d.steps().start = [&d, first, shared](Scene &s) { twoModels(s, first.string(), shared ? &d : nullptr); };
                d.start();
                const rd::Image read = d.picture();
                REQUIRE(d.application->lightmaps() != nullptr);
                CHECK(d.application->lightmaps()->active());
                const std::vector<std::uint32_t> flat = d.places(d.steps().made.at(0));
                const std::vector<std::uint32_t> tilted = d.places(d.steps().made.at(1));
                REQUIRE(flat.size() == 2);
                REQUIRE(tilted.size() == 2);
                std::vector<std::uint32_t> all = flat;
                all.insert(all.end(), tilted.begin(), tilted.end());
                std::sort(all.begin(), all.end());
                CHECK(all == std::vector<std::uint32_t>{0, 1, 2, 3}); // each draw of each object, its own
                if (shared)
                    CHECK(d.component(d.steps().made.at(0))->model == d.component(d.steps().made.at(1))->model);
                // The light baked on each : the flat one full sun, the tilted one cos 60°.
                for (const std::uint32_t object : flat)
                    CHECK(rd::sampleLightmap(lightmaps, object, centre).g == doctest::Approx(0.8f).epsilon(0.02));
                for (const std::uint32_t object : tilted)
                    CHECK(rd::sampleLightmap(lightmaps, object, centre).g == doctest::Approx(0.4f).epsilon(0.03));
                // On screen (seen from above) : the flat object on the left is brighter than the tilted one on the right ; with
                // the lightmaps off, both are black (the sun is Baked).
                // (9 m above, 60° : about 9 pixels per metre ; the objects are 2 m on each side of the centre, their slabs 1.5 m on
                // each side of their object.)
                const std::uint32_t y = read.height / 2 - read.height / 7;
                const std::uint32_t side = read.width * 3 / 16;
                const int one = pixelAt(read, read.width / 2 - side, y);
                const int other = pixelAt(read, read.width / 2 + side, y);
                const int bright = std::max(one, other);
                const int dim = std::min(one, other);
                INFO("bright " << bright << ", dim " << dim);
                CHECK(bright > 60);
                CHECK(dim > 15);
                CHECK(bright - dim > 15);
                d.application->lightmaps()->setEnabled(false);
                const rd::Image off = d.picture();
                CHECK(pixelAt(off, read.width / 2 - side, y) <= 3);
                CHECK(pixelAt(off, read.width / 2 + side, y) <= 3);
                CHECK(d.application->device().validationErrorCount() == 0);
                CHECK(d.game.error().empty());
            }
            std::error_code ec;
            fs::remove_all(fileFor8(backend, "x").parent_path(), ec);
        }
    }

    TEST_CASE("M10-L7c8 an animated model is refused (lightmaps are for static objects) ; a model without lightmap UVs hides the "
              "light of the bake and gets no place ; a group gives it to its static models")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            const fs::path file = fileFor8(backend, "refused");
            // A floor (a shape) that contributes ; above it, a model WITHOUT lightmap UVs that contributes (it shades the floor) ; an
            // animated model, refused ; a static model in a group that contributes.
            const auto scene = [file](bool roof)
            {
                return [file, roof](Scene &scene)
                {
                    ProbeLm8 &s = static_cast<ProbeLm8 &>(scene);
                    StepsLm8 &steps = s.data<StepsLm8>();
                    steps.made.push_back(s.plane({.size = {12.0f, 1.0f, 12.0f}, .color = Color::grey}).setContributeGI());
                    // A closed box (a slab alone, seen from behind, would let the light through) ; no UV2 asked.
                    const Entity cover =
                        s.model(crateModel({2.0f, 0.1f, 2.0f}, {0.5f, 0.5f, 0.5f, 1.0f}), {.position = {0.0f, 2.0f, 0.0f}});
                    if (roof)
                        cover.setContributeGI();
                    steps.made.push_back(cover);
                    steps.made.push_back(
                        s.model(movingSlab(), {.position = {40.0f, 0.0f, 0.0f}, .generateLightmapUvs = true}).setContributeGI());
                    const Group decor = s.group("decor");
                    // Its first primitive is degenerate (refused by the unwrap) : the slab after it still gets its UV2 and a place.
                    steps.made.push_back(
                        decor.model(slabAfterDegenerate(2.0f), {.position = {-4.5f, 0.5f, 0.0f}, .generateLightmapUvs = true}));
                    steps.made.push_back(decor.model(movingSlab(), {.position = {44.0f, 0.0f, 0.0f}}));
                    decor.setContributeGI();
                    s.sunLight({0.0f, -1.0f, 0.0f}, Color::white, 0.8f).setLightMode(LightMode::Baked);
                    s.ambientLight(0.0f);
                    s.placeCamera({0.0f, 9.0f, 0.01f}, {0.0f, 0.0f, 0.0f});
                    s.bakedLighting(file.string());
                };
            };
            float lit = 0.0f;
            for (const bool roof : {false, true})
            {
                CAPTURE(roof);
                bakeWith8(backend, scene(roof), file);
                auto data = rd::loadBakedLighting(file);
                REQUIRE(data.has_value());
                REQUIRE(data->lightmaps.has_value());
                // The floor and the static model of the group ; neither the animated ones nor the model without lightmap UVs.
                REQUIRE(data->lightmaps->objects.size() == 2);
                // The floor is the object of 4 vertices... as is the slab : told apart by their transformation (the floor at y = 0).
                std::uint32_t floor = 0;
                for (std::uint32_t i = 0; i < 2; ++i)
                    if (data->lightmaps->fingerprint.objects[i].transform[3].y == 0.0f)
                        floor = i;
                // `MeshBuilder::addPlane` : UV2 of the centre of the floor = (0.5, 0.5) (as in the tests of L7c-7).
                const float under = rd::sampleLightmap(*data->lightmaps, floor, {0.5f, 0.5f}).g;
                if (!roof)
                    lit = under;
                else
                {
                    INFO("under the model : " << under << ", without it : " << lit);
                    CHECK(lit == doctest::Approx(0.8f).epsilon(0.02));
                    CHECK(under < 0.1f); // the model without UV2 hides the sun : it is seen by the bake
                }
                const std::size_t warned = refusedWarnings8();
                DrivenLm8 d(backend, false);
                d.game.enableBakedLighting();
                d.steps().start = scene(roof);
                d.start();
                d.picture();
                CHECK(refusedWarnings8() - warned == 1); // the degenerate primitive of the group's model, named once
                REQUIRE(d.application->lightmaps() != nullptr);
                CHECK(d.application->lightmaps()->active());
                const std::vector<Entity> &made = d.steps().made;
                CHECK(made.at(1).contributeGI() == roof);
                CHECK(d.places(made.at(1)).empty());    // no lightmap UVs : no place
                CHECK_FALSE(made.at(2).contributeGI()); // animated : refused
                CHECK(d.places(made.at(2)).empty());
                CHECK(made.at(3).contributeGI()); // by its group
                // Two draws : the degenerate primitive, without UV2 and without place ; the slab after it, with its place.
                const std::vector<std::uint32_t> decorPlaces = d.places(made.at(3));
                REQUIRE(decorPlaces.size() == 2);
                CHECK(decorPlaces[0] == app::kNoLightmap);
                CHECK(decorPlaces[1] != app::kNoLightmap);
                CHECK_FALSE(made.at(4).contributeGI()); // animated : passed by the group
                CHECK(d.application->device().validationErrorCount() == 0);
                CHECK(d.game.error().empty());
            }
            std::error_code ec;
            fs::remove_all(file.parent_path(), ec);
        }
    }

    TEST_CASE("M10-L7c8 without setContributeGI on a model nothing changes : no lightmap in the file (the same bytes at two bakes, "
              "with or without generateLightmapUvs), no lightmap plugin, and the same picture with or without the generated UVs")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            const auto scene = [](const fs::path &file, bool uvs)
            {
                return [file, uvs](Scene &scene)
                {
                    ProbeLm8 &s = static_cast<ProbeLm8 &>(scene);
                    s.data<StepsLm8>().made.push_back(s.model(crateModel({1.0f, 0.5f, 1.0f}, {0.8f, 0.3f, 0.2f, 1.0f}),
                                                              {.position = {0.0f, 0.5f, 0.0f}, .generateLightmapUvs = uvs}));
                    s.plane({.size = {8.0f, 1.0f, 8.0f}, .color = Color::white});
                    s.sunLight({-0.6f, -1.0f, -0.2f}, Color::white, 1.0f).setLightMode(LightMode::Baked);
                    s.ambientLight(0.2f);
                    s.placeCamera({1.5f, 2.0f, 3.0f}, {-0.6f, 0.3f, 0.0f});
                    s.irradianceVolume({-3.0f, 0.0f, -3.0f}, {3.0f, 3.0f, 3.0f}, 1.5f);
                    s.bakedLighting(file.string());
                };
            };
            const fs::path plain1 = fileFor8(backend, "plain1");
            const fs::path plain2 = fileFor8(backend, "plain2");
            const fs::path withUvs = fileFor8(backend, "plain_uvs");
            bakeWith8(backend, scene(plain1, false), plain1);
            bakeWith8(backend, scene(plain2, false), plain2);
            bakeWith8(backend, scene(withUvs, true), withUvs);
            const std::vector<char> bytes = bytesOf8(plain1);
            CHECK(bytes.size() > 1000);
            CHECK(bytes == bytesOf8(plain2));
            CHECK(bytes == bytesOf8(withUvs)); // UV2 alone bake nothing
            auto data = rd::loadBakedLighting(plain1);
            REQUIRE(data.has_value());
            CHECK(data->volume.has_value());
            CHECK_FALSE(data->lightmaps.has_value());
            const std::vector<std::byte> again = rd::encodeBakedLighting(*data);
            CHECK(std::equal(again.begin(), again.end(), bytes.begin(), bytes.end(),
                             [](std::byte a, char b) { return a == static_cast<std::byte>(b); }));
            rd::Image pictures[2];
            for (const bool uvs : {false, true})
            {
                DrivenLm8 d(backend, false);
                d.game.enableBakedLighting();
                d.steps().start = scene(plain1, uvs);
                d.start();
                pictures[uvs ? 1 : 0] = d.picture();
                CHECK(d.application->lightmaps() == nullptr);
                CHECK_FALSE(d.steps().made.at(0).contributeGI());
                CHECK(d.places(d.steps().made.at(0)).empty());
                CHECK((d.application->sceneSystem().lights().bakedLighting() == rd::BakedLightingState::kLoaded));
                CHECK(d.application->device().validationErrorCount() == 0);
            }
            CHECK(largestDifference8(pictures[0], pictures[1]) == 0);
            std::error_code ec;
            fs::remove_all(plain1.parent_path(), ec);
        }
    }

    TEST_CASE("M10bis-G1090 a model of an object file baked from its sources (orosmo bake, debug) is read from its compiled .asset "
              "(final build), and the other way ; a stale bake is refused with one clear warning")
    {
        REQUIRE_GPU_ALLOWED();
        tests::TempDir dir{"m10bis_g1090"};
        const fs::path root = dir.path / "assets";
        const fs::path out = dir.path / "bin" / "assets";
        fs::create_directories(root / "props");
        REQUIRE(as::saveGltf(slabModel(30.0f), root / "props" / "floor.glb").has_value());
        std::ofstream(root / "props" / "floor.object.json", std::ios::binary)
            << R"({"version":1,"mesh":"floor.glb","generateLightmapUvs":true})";
        as::BuildOptions options;
        options.root = root;
        options.out = out;
        options.compile.texture.uastcLevel = 0;
        options.compile.texture.zstd = false;
        const as::BuildReport report = tests::valueOf(as::buildAssets(options));
        for (const auto &failure : report.failures)
            MESSAGE(failure.file, ": ", failure.error.message);
        REQUIRE(report.ok());
        const auto reading = [&](AssetFiles files)
        { return [&, files](Game &game) { game.setAssetFiles(files).setAssetDirectory(files == AssetFiles::Sources ? root : out); }; };
        // What changed (G1090) : the compiled geometry is not the one of the sources, their fingerprint of the sources is the same.
        {
            std::ifstream in(out / "props" / "floor.asset", std::ios::binary);
            const std::vector<char> raw{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
            std::vector<std::byte> bytes(raw.size());
            std::transform(raw.begin(), raw.end(), bytes.begin(), [](char c) { return static_cast<std::byte>(c); });
            const as::LoadedObject compiled = tests::valueOf(as::loadObject(bytes));
            const as::ResolvedObject resolved = tests::valueOf(as::resolveObject(
                tests::valueOf(as::parseObject(R"({"version":1,"mesh":"floor.glb","generateLightmapUvs":true})", "floor.object.json"))));
            const as::LoadedObject source = tests::valueOf(as::loadObjectSource(resolved, root / "props"));
            const as::MeshPrimitive &c = compiled.model->meshes.at(0).primitives.at(0);
            const as::MeshPrimitive &p = source.model->meshes.at(0).primitives.at(0);
            CHECK(as::geometryFingerprint(c) != as::geometryFingerprint(p));
            CHECK(c.sourceFingerprint == p.sourceFingerprint);
        }
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            const fs::path fromSources = fileFor8(backend, "object_sources");
            const fs::path fromCompiled = fileFor8(backend, "object_compiled");
            const auto scene = [](const fs::path &file) { return [file](Scene &s) { litObjectSlab(s, file.string()); }; };
            bakeWith8(backend, scene(fromSources), fromSources, false, reading(AssetFiles::Sources));
            bakeWith8(backend, scene(fromCompiled), fromCompiled, false, reading(AssetFiles::Compiled));
            auto sources = rd::loadBakedLighting(fromSources);
            auto compiled = rd::loadBakedLighting(fromCompiled);
            REQUIRE(sources.has_value());
            REQUIRE(compiled.has_value());
            REQUIRE(sources->lightmaps.has_value());
            REQUIRE(compiled->lightmaps.has_value());
            REQUIRE(sources->lightmaps->fingerprint.objects.size() == 1);
            REQUIRE(compiled->lightmaps->fingerprint.objects.size() == 1);
            // The same fingerprint, whichever files the bake read (the one of the sources).
            const rd::LightmapObjectFingerprint &a = sources->lightmaps->fingerprint.objects[0];
            const rd::LightmapObjectFingerprint &b = compiled->lightmaps->fingerprint.objects[0];
            CHECK(a.geometry == b.geometry);
            CHECK(a.vertexCount == 4);
            CHECK(b.vertexCount == 4);
            CHECK(a.indexCount == b.indexCount);

            // Each file read by each version : lightmaps used, the floor in its place, no warning, the same picture.
            std::vector<rd::Image> pictures;
            for (const fs::path &file : {fromSources, fromCompiled})
                for (const AssetFiles files : {AssetFiles::Sources, AssetFiles::Compiled})
                {
                    CAPTURE(file.filename().string());
                    CAPTURE(static_cast<int>(files));
                    const std::uint64_t since = orosmo::core::Logger::LastSequence();
                    DrivenLm8 d(backend, false);
                    reading(files)(d.game);
                    d.game.enableBakedLighting();
                    d.steps().start = scene(file);
                    d.start();
                    pictures.push_back(d.picture());
                    REQUIRE(d.application->lightmaps() != nullptr);
                    CHECK(d.application->lightmaps()->active());
                    CHECK(d.places(d.steps().made.at(0)) == std::vector<std::uint32_t>{0});
                    CHECK(warnings8(since, "made for another scene") == 0);
                    CHECK(centrePixel8(pictures.back()) > 60); // the Baked sun, from the lightmap (no ambient)
                    CHECK(largestDifference8(pictures.back(), pictures.front()) <= 3);
                    CHECK(d.application->device().validationErrorCount() == 0);
                    CHECK(d.game.error().empty());
                }

            // A stale bake : the floor of the sources changed since (another size), the .asset not compiled again ; the sources
            // are read : refused, the light probes instead, ONE warning that says why, even when the file is read again.
            REQUIRE(as::saveGltf(slabModel(20.0f), root / "props" / "floor.glb").has_value());
            {
                const std::uint64_t since = orosmo::core::Logger::LastSequence();
                DrivenLm8 d(backend, false);
                reading(AssetFiles::Sources)(d.game);
                d.game.enableBakedLighting();
                d.steps().start = scene(fromSources);
                d.start();
                d.picture();
                REQUIRE(d.application->lightmaps() != nullptr);
                CHECK_FALSE(d.application->lightmaps()->active());
                CHECK(d.places(d.steps().made.at(0)).empty());
                CHECK(warnings8(since, "made for another scene (static object 0: its mesh changed") == 1);
                CHECK(warnings8(since, "orosmo bake") == 1);
                CHECK(d.application->loadBakedLighting(fromSources).has_value());
                d.picture();
                CHECK(warnings8(since, "made for another scene") == 1);
                CHECK(d.application->device().validationErrorCount() == 0);
            }
            REQUIRE(as::saveGltf(slabModel(30.0f), root / "props" / "floor.glb").has_value());
            std::error_code ec;
            fs::remove_all(fromSources.parent_path(), ec);
        }
    }

    TEST_CASE("M10-L7c8 pictures before / after of the workshop with a model (OROSMO_TEST_DUMP=<folder>, for the devlog ; skipped "
              "without it)")
    {
        REQUIRE_GPU_ALLOWED();
        const char *folder = std::getenv("OROSMO_TEST_DUMP");
        if (folder == nullptr || *folder == '\0')
            return;
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            const std::string tag(rhi::toString(backend));
            const fs::path dir(folder);
            std::error_code ec;
            fs::create_directories(dir, ec);
            const auto sized = [](DrivenLm8 &d)
            {
                d.game.setWindowSize(640, 400);
                d.game.enableShadows();
            };
            // Before : the crate does not contribute (L7c-7 : a model is not seen by the bake). After : it does.
            for (const bool lightmapped : {false, true})
            {
                const fs::path file = fileFor8(backend, lightmapped ? "workshop_model" : "workshop_plain");
                fs::remove(file, ec);
                {
                    DrivenLm8 d(backend, true);
                    sized(d);
                    d.game.enableBakedLighting(); // Medium, the default
                    d.steps().start = [file, lightmapped](Scene &s) { workshopWithModel(s, file.string(), lightmapped); };
                    const auto began = std::chrono::steady_clock::now();
                    d.start();
                    int frames = 0;
                    while (d.step() && frames < 300)
                        ++frames;
                    const std::string what = lightmapped ? " (model lightmapped)" : " (model not baked)";
                    MESSAGE(tag, what, " : bake ",
                            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count(), " ms, file ",
                            fs::file_size(file), " bytes");
                }
                DrivenLm8 d(backend, false);
                sized(d);
                d.game.enableBakedLighting();
                d.steps().start = [file, lightmapped](Scene &s) { workshopWithModel(s, file.string(), lightmapped); };
                d.start();
                const rd::Image picture = d.picture(5);
                CHECK(d.application->lightmaps() != nullptr);
                CHECK(d.application->device().validationErrorCount() == 0);
                CHECK(rd::savePng(picture, dir / (std::string("m10-l7c8-") +
                                                  (lightmapped ? "apres-modele-lightmap-" : "avant-modele-sans-lightmap-") + tag + ".png"))
                          .has_value());
                fs::remove(file, ec);
            }
        }
    }
}
