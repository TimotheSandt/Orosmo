// M10 bis L11 (REN-08, G156) : ombres restantes. Partie CPU sans GPU (cache des cascades : décalage entier entre deux vues d'une
// cascade, bandes entrantes, profondeur recopiée, cellule) ; partie GPU sur chaque backend (suite « renderer/shadow-cascades/gpu ») :
// le cache n'est pas redessiné quand la caméra glisse de moins d'une cellule et l'image reste celle d'un dessin complet, le fondu entre
// cascades efface la couture à la frontière (PCF, PCSS, deux résolutions), l'ombre de contact apparaît là où la marche vers la lumière
// rencontre un objet et pas quand elle est éteinte, coût GPU mesuré par les minuteries du profileur ; validation Vulkan à 0.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/gpu_fixture.hpp"

#include <orosmo/core/profiler.hpp>
#include <orosmo/renderer/camera.hpp>
#include <orosmo/renderer/gpu_timer.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/mesh.hpp>
#include <orosmo/renderer/mesh_builder.hpp>
#include <orosmo/renderer/scene_renderer.hpp>
#include <orosmo/renderer/shadow_feature.hpp>
#include <orosmo/renderer/shadows.hpp>

#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace rd = orosmo::renderer;

namespace
{

rd::CameraShape testCamera()
{
    rd::CameraShape camera;
    camera.position = {0.3f, 2.0f, -0.7f};
    camera.forward = glm::normalize(glm::vec3(0.0f, -0.3f, -1.0f));
    camera.right = glm::normalize(glm::cross(camera.forward, glm::vec3(0.0f, 1.0f, 0.0f)));
    camera.up = glm::cross(camera.right, camera.forward);
    camera.halfX = std::tan(glm::radians(35.0f));
    camera.halfY = std::tan(glm::radians(25.0f));
    camera.nearPlane = 0.1f;
    return camera;
}

// Pixel (colonne, rangée, profondeur) d'un point du monde dans la vue `fit` d'une tuile de `size` pixels (rangée 0 en haut).
glm::dvec3 tilePixel(const rd::ShadowViewFit &fit, const glm::vec3 &world, std::uint32_t size)
{
    const glm::vec4 clip = fit.viewProjection * glm::vec4(world, 1.0f);
    return {(0.5 + 0.5 * clip.x) * size, (0.5 - 0.5 * clip.y) * size, clip.z};
}

} // namespace

TEST_SUITE("renderer/shadow-cascades")
{
    TEST_CASE("M10bis-L11 cascadeCacheOffset: whole-texel offset between two views of a cascade, pixels and depth line up; others refused")
    {
        const glm::vec3 toLight = glm::normalize(glm::vec3(0.4f, 1.0f, 0.3f));
        constexpr std::uint32_t kRes = 512;
        const rd::CameraShape camera = testCamera();
        const rd::ShadowViewFit cached = rd::fitCascade(camera, 0.5f, 12.0f, toLight, kRes, 20.0f);
        CHECK(cached.lightHalf == doctest::Approx(0.5f * cached.texelWorld * kRes));
        CHECK(cached.farPlane - cached.nearPlane == doctest::Approx(cached.depthRange));
        for (const glm::vec3 move : {glm::vec3(0.0f), glm::vec3(0.03f, 0.0f, 0.0f), glm::vec3(0.5f, 0.0f, -0.2f),
                                     glm::vec3(-1.3f, 0.1f, 0.7f), glm::vec3(0.0f, -0.4f, 0.0f)})
        {
            INFO("move ", move.x, " ", move.y, " ", move.z);
            rd::CameraShape moved = camera;
            moved.position += move;
            const rd::ShadowViewFit fine = rd::fitCascade(moved, 0.5f, 12.0f, toLight, kRes, 20.0f);
            const std::optional<glm::ivec3> offset = rd::cascadeCacheOffset(cached, fine);
            REQUIRE(offset.has_value());
            if (move == glm::vec3(0.0f))
            {
                CHECK(*offset == glm::ivec3(0));
            }
            const float bias = rd::cascadeCacheDepthBias(cached, offset->z);
            // Un point du monde : son pixel dans le cache = son pixel dans la vue de l'image + décalage ; sa profondeur dans la vue de
            // l'image = celle du cache + biais (ce que fait shadow_tile.frag).
            for (const glm::vec3 p :
                 {glm::vec3(0.0f), glm::vec3(1.5f, 0.2f, -4.0f), glm::vec3(-2.0f, 1.0f, -8.0f), glm::vec3(3.0f, -0.5f, -2.0f)})
            {
                const glm::dvec3 a = tilePixel(cached, p, kRes);
                const glm::dvec3 b = tilePixel(fine, p, kRes);
                CHECK(std::abs(a.x - b.x - offset->x) < 2e-2);
                CHECK(std::abs(a.y - b.y - offset->y) < 2e-2);
                CHECK(std::abs(a.z + bias - b.z) < 1e-5);
            }
        }
        // Pas comparables : autre résolution, autre lumière.
        CHECK_FALSE(rd::cascadeCacheOffset(cached, rd::fitCascade(camera, 0.5f, 12.0f, toLight, 256, 20.0f)).has_value());
        CHECK_FALSE(
            rd::cascadeCacheOffset(cached, rd::fitCascade(camera, 0.5f, 12.0f, glm::normalize(glm::vec3(0.5f, 1, 0.3f)), kRes, 20.0f))
                .has_value());
        CHECK_FALSE(rd::cascadeCacheOffset(cached, rd::fitCascade(camera, 0.5f, 14.0f, toLight, kRes, 20.0f)).has_value());
    }

    TEST_CASE("M10bis-L11 cascadeCacheStrips: the strips cover exactly the pixels without a source in the shifted cache, without overlap")
    {
        constexpr std::uint32_t kTile = 16;
        for (int ox = -6; ox <= 6; ++ox)
        {
            for (int oy = -6; oy <= 6; ++oy)
            {
                std::array<rd::TileRect, 2> strips{};
                const std::uint32_t count = rd::cascadeCacheStrips({ox, oy, 3}, kTile, strips);
                CHECK(count == static_cast<std::uint32_t>((ox != 0) + (oy != 0)));
                for (std::uint32_t y = 0; y < kTile; ++y)
                {
                    for (std::uint32_t x = 0; x < kTile; ++x)
                    {
                        const int sx = static_cast<int>(x) + ox;
                        const int sy = static_cast<int>(y) + oy;
                        const bool missing = sx < 0 || sy < 0 || sx >= static_cast<int>(kTile) || sy >= static_cast<int>(kTile);
                        int covered = 0;
                        for (std::uint32_t i = 0; i < count; ++i)
                        {
                            const rd::TileRect &r = strips[i];
                            covered += x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height ? 1 : 0;
                        }
                        INFO("offset ", ox, " ", oy, " pixel ", x, " ", y);
                        CHECK(covered == (missing ? 1 : 0));
                    }
                }
            }
        }
    }

    TEST_CASE("M10bis-L11 cascade cache: copied depth (empty stays empty, clamped), the cell holds every view of the cell, strip regions")
    {
        CHECK(rd::cascadeCacheCopyDepth(1.0f, -0.25f) == 1.0f); // vide : reste vide
        CHECK(rd::cascadeCacheCopyDepth(0.5f, 0.0f) == 0.5f);   // décalage nul : copie exacte
        CHECK(rd::cascadeCacheCopyDepth(0.5f, 0.125f) == 0.625f);
        CHECK(rd::cascadeCacheCopyDepth(0.05f, -0.25f) == 0.0f); // devant le plan proche : plaqué sur lui
        CHECK(rd::cascadeCacheCopyDepth(0.95f, 0.25f) == 1.0f);

        const glm::vec3 toLight = glm::normalize(glm::vec3(0.4f, 1.0f, 0.3f));
        constexpr std::uint32_t kRes = 256;
        constexpr std::uint32_t kMargin = 32;
        const rd::CameraShape camera = testCamera();
        const rd::ShadowViewFit cached = rd::fitCascade(camera, 0.5f, 12.0f, toLight, kRes, 20.0f);
        const rd::ShadowViewFit cell = rd::cascadeCacheCell(cached, kMargin);
        CHECK(cell.view == cached.view);
        CHECK(cell.lightHalf == doctest::Approx(cached.lightHalf + kMargin * cached.texelWorld));
        int compared = 0;
        for (float dx = -1.0f; dx <= 1.0f; dx += 0.25f)
        {
            rd::CameraShape moved = camera;
            moved.position += glm::vec3(dx, 0.3f * dx, -0.5f * dx);
            const rd::ShadowViewFit fine = rd::fitCascade(moved, 0.5f, 12.0f, toLight, kRes, 20.0f);
            const auto offset = rd::cascadeCacheOffset(cached, fine);
            REQUIRE(offset.has_value());
            if (std::abs(offset->x) > static_cast<int>(kMargin) || std::abs(offset->y) > static_cast<int>(kMargin) ||
                std::abs(offset->z) > static_cast<int>(kMargin))
            {
                continue;
            }
            ++compared;
            // Toute vue de la cellule est dans la région de la cellule (rejet des casters du cache et empreinte).
            const float t = cached.texelWorld * 1e-3f;
            CHECK(fine.lightCenter.x - fine.lightHalf >= cell.lightCenter.x - cell.lightHalf - t);
            CHECK(fine.lightCenter.x + fine.lightHalf <= cell.lightCenter.x + cell.lightHalf + t);
            CHECK(fine.lightCenter.y - fine.lightHalf >= cell.lightCenter.y - cell.lightHalf - t);
            CHECK(fine.lightCenter.y + fine.lightHalf <= cell.lightCenter.y + cell.lightHalf + t);
            CHECK(fine.nearPlane >= cell.nearPlane - t);
            CHECK(fine.farPlane <= cell.farPlane + t);
            // Région d'une bande : ses pixels (centres) projetés par sa vue tombent dans [-1, 1].
            std::array<rd::TileRect, 2> strips{};
            const std::uint32_t count = rd::cascadeCacheStrips(*offset, kRes, strips);
            for (std::uint32_t i = 0; i < count; ++i)
            {
                const rd::ShadowViewFit region = rd::cascadeStripView(fine, strips[i]);
                for (const glm::vec2 corner :
                     {glm::vec2(strips[i].x, strips[i].y), glm::vec2(strips[i].x + strips[i].width, strips[i].y + strips[i].height)})
                {
                    const float lx = fine.lightCenter.x - fine.lightHalf + corner.x * fine.texelWorld;
                    const float ly = fine.lightCenter.y + fine.lightHalf - corner.y * fine.texelWorld;
                    const glm::vec4 clip = region.projection * glm::vec4(lx, ly, -0.5f * (fine.nearPlane + fine.farPlane), 1.0f);
                    CHECK(std::abs(clip.x) < 1.0f);
                    CHECK(std::abs(clip.y) < 1.0f);
                }
            }
        }
        CHECK(compared > 3);
    }
}

// ── GPU ────────────────────────────────────────────────────────────────────────────────────────────────────────────

namespace
{

fs::path shaderDir() { return tests::repoRoot(__FILE__) / "shaders" / "rhi"; }

std::string readText(const fs::path &path)
{
    std::ifstream in(path);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

// Carré horizontal (normale +Y) à la hauteur y, gris `gray`.
rd::MeshData quadData(float x0, float z0, float x1, float z1, float y, float gray, const char *name)
{
    rd::MeshData d;
    d.vertices = {x0, y, z0, 0, 1, 0, gray, gray, gray, //
                  x1, y, z0, 0, 1, 0, gray, gray, gray, //
                  x1, y, z1, 0, 1, 0, gray, gray, gray, //
                  x0, y, z1, 0, 1, 0, gray, gray, gray};
    d.indices = {0, 1, 2, 0, 2, 3};
    d.attributeSizes = {3, 3, 3};
    d.name = name;
    return d;
}

// Matériau de test : rouge = visibilité de la lumière 0 telle que la calcule shadow_receiver.glsl (avec les ombres de contact si
// `contact`).
std::string probeSource(bool contact)
{
    return std::string("#version 450\n#define OROSMO_SHADOWS 1\n") + (contact ? "#define OROSMO_CONTACT_SHADOWS 1\n" : "") + R"(
layout(location = 0) in vec3 normal;
layout(location = 1) in vec3 crntPos;
layout(location = 2) in vec3 color;
layout(location = 0) out vec4 FragColor;
layout(set = 0, binding = 0, std140) uniform CamBlock { vec3 position; mat4 matrix; } camera;
#include "shadow_receiver.glsl"
void main()
{
    float s = orosmoLightShadow(0, crntPos, normalize(normal), normalize(vec3(0.5, 1.0, 0.0)), camera.position);
    FragColor = vec4(s, s, s, 1.0);
}
)";
}

rd::ShadowSettings baseSettings()
{
    rd::ShadowSettings s;
    s.atlasSize = 1024;
    s.cascadeCount = 2;
    s.cascadeResolution = 256;
    s.maxDistance = 40.0f;
    s.cascadeUpdateInterval = {1, 1, 1, 1};
    s.softRotate = false; // même motif partout : profils déterministes
    return s;
}

struct L11Scene
{
    Gpu gpu;
    std::unique_ptr<rd::ShaderLibrary> library;
    std::unique_ptr<rd::PipelineCache> pipelines;
    std::unique_ptr<rd::SceneRenderer> renderer;
    rd::ShadowFeature *shadows = nullptr;
    rd::LightManager lights;
    rd::Camera camera;
    std::vector<rd::Mesh> receivers; // dessinés à chaque image
    std::vector<rd::Mesh> casters;
    TextureHandle out;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    bool outsidePrepass = false; // un dessin externe absent de la pré-passe (il ne dessine rien) à chaque image

    L11Scene(Backend backend, const rd::ShadowSettings &settings, std::uint32_t w, std::uint32_t h) : gpu(backend), width(w), height(h)
    {
        if (!gpu.device)
        {
            return;
        }
        rd::ShaderLibraryConfig config;
        config.includeRoots = {shaderDir()};
        library = std::make_unique<rd::ShaderLibrary>(*gpu.device, config);
        pipelines = std::make_unique<rd::PipelineCache>(*gpu.device);
        auto created = rd::SceneRenderer::create(*gpu.device, *library, *pipelines, {.shaderDirectory = shaderDir()});
        INFO((created ? std::string() : created.error().message));
        REQUIRE(created.has_value());
        renderer = std::move(*created);
        auto feature = rd::ShadowFeature::create(*gpu.device, *library, *pipelines, shaderDir(), settings);
        INFO((feature ? std::string() : feature.error().message));
        REQUIRE(feature.has_value());
        auto added = renderer->addFeature(std::move(*feature));
        REQUIRE(added.has_value());
        shadows = static_cast<rd::ShadowFeature *>(*added);
        auto l = rd::LightManager::create(*gpu.device);
        REQUIRE(l.has_value());
        lights = std::move(*l);
        lights.setAmbientLight({1, 1, 1}, 0.2f);
        renderer->setLights(&lights);
        shadows->setLights(&lights);
        renderer->setOutputResolution(width, height);
        camera.setPerspective();
        camera.setFovDegrees(60.0f);
        camera.setAspect(width, height);
        camera.setNearPlane(0.1f);
        camera.setFarPlane(200.0f);
        camera.setUp({0.0f, 1.0f, 0.0f});
        out = gpu.target(Format::kRGBA8Unorm, {width, height}, "l11.output");
        receivers.reserve(8);
        casters.reserve(8);
    }
    ~L11Scene() { renderer.reset(); }

    std::shared_ptr<rd::ShaderProgram> probe(bool contact)
    {
        auto program = library->graphicsFromSource(contact ? "l11-probe-contact" : "l11-probe", readText(shaderDir() / "mesh.vert"),
                                                   probeSource(contact), {});
        INFO((program ? std::string() : program.error().message));
        REQUIRE(program.has_value());
        return *program;
    }

    rd::Mesh &addReceiver(rd::Mesh mesh, const std::shared_ptr<rd::ShaderProgram> &program)
    {
        receivers.push_back(std::move(mesh));
        receivers.back().setProgram(program);
        receivers.back().setMaterialGroup(shadows->receiverGroup());
        return receivers.back();
    }

    void sun(const glm::vec3 &toLight, rd::LightMobility mobility, rd::ShadowMode mode, const rd::LightShadowParams &params = {})
    {
        rd::Light light = rd::directionalLight(toLight, {1, 1, 1}, 1.0f);
        light.mobility = mobility;
        light.shadowMode = mode;
        if (lights.lights().empty())
        {
            lights.addLight(light);
        }
        else
        {
            REQUIRE(lights.setLight(0, light).has_value());
        }
        REQUIRE(lights.upload().has_value());
        shadows->setLightParams(0, params);
    }

    rd::ShadowStats frame()
    {
        gpu.run(
            [&](CommandEncoder &e)
            {
                REQUIRE(renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                REQUIRE(renderer->setCamera(camera).has_value());
                for (rd::Mesh &m : receivers)
                {
                    REQUIRE(renderer->drawMesh(m, camera).has_value());
                }
                if (outsidePrepass)
                {
                    REQUIRE(renderer
                                ->drawCustom([](CommandEncoder &, BindGroupHandle) -> orosmo::core::Result<> { return {}; })
                                .has_value());
                }
                auto r = renderer->endFrame({out, Format::kRGBA8Unorm, {width, height}});
                INFO((r ? std::string() : r.error().message));
                REQUIRE(r.has_value());
            });
        return shadows->stats();
    }

    // Canal rouge de toute l'image, rangée 0 en haut.
    std::vector<int> image()
    {
        TextureCopy c;
        c.size = {width, height, 1};
        auto r = gpu.device->readTexture(out, c);
        INFO((r ? std::string() : r.error().message));
        REQUIRE(r.has_value());
        REQUIRE(r->size() >= std::size_t{width} * height * 4);
        std::vector<int> red(std::size_t{width} * height);
        for (std::size_t i = 0; i < red.size(); ++i)
        {
            red[i] = static_cast<int>(static_cast<std::uint8_t>((*r)[i * 4]));
        }
        return red;
    }

    // Pixel (colonne, rangée) du point du monde `p`.
    glm::ivec2 pixelOf(const glm::vec3 &p) const
    {
        const glm::vec4 clip = camera.matrix() * glm::vec4(p, 1.0f);
        const glm::vec2 ndc = glm::vec2(clip) / clip.w;
        return {static_cast<int>(std::floor((0.5f + 0.5f * ndc.x) * static_cast<float>(width))),
                static_cast<int>(std::floor((0.5f - 0.5f * ndc.y) * static_cast<float>(height)))};
    }
};

// Pavés de 0,4 m posés en grille sur le sol (un seul maillage) : casters fixes partout dans les cascades.
rd::Mesh boxGrid(orosmo::rhi::Device &device, int half, float spacing)
{
    rd::MeshBuilder builder(rd::MeshLayout::kColored);
    for (int i = -half; i <= half; ++i)
    {
        for (int j = -half; j <= half; ++j)
        {
            builder.addBox(glm::vec3(0.2f, 0.3f + 0.1f * static_cast<float>((i + j + 2 * half) % 3), 0.2f), glm::vec4(1.0f),
                           glm::vec3(static_cast<float>(i) * spacing, 0.4f, static_cast<float>(j) * spacing));
        }
    }
    auto mesh = builder.create(device);
    REQUIRE(mesh.has_value());
    return std::move(*mesh);
}

} // namespace

TEST_SUITE("renderer/shadow-cascades/gpu")
{
    TEST_CASE(
        "M10bis-L11 cascade cache (G156): a camera gliding by less than a cell redraws no static geometry, same image as a full redraw")
    {
        FOR_EACH_BACKEND(backend)
        {
            const glm::vec3 toLight = glm::normalize(glm::vec3(0.4f, 1.0f, 0.3f));
            struct Run
            {
                std::uint32_t staticRedraws = 0;
                std::uint32_t shifts = 0;
                std::uint32_t strips = 0;
                std::uint32_t updated = 0;
                std::vector<int> cached;
                std::vector<int> full;
            };
            const auto glide = [&](std::uint32_t cell)
            {
                rd::ShadowSettings settings = baseSettings();
                settings.maxDistance = 20.0f;
                settings.cascadeCacheTexels = cell;
                L11Scene scene(backend, settings, 128, 128);
                REQUIRE(scene.gpu.device);
                const auto probe = scene.probe(false);
                auto g = rd::Mesh::create(*scene.gpu.device, quadData(-40, -40, 40, 40, 0.0f, 1.0f, "ground"));
                REQUIRE(g.has_value());
                scene.addReceiver(std::move(*g), probe);
                scene.casters.push_back(boxGrid(*scene.gpu.device, 7, 1.5f));
                REQUIRE(scene.shadows->addMeshCaster(scene.casters.back(), rd::Aabb::empty(), rd::CasterMobility::kStatic).has_value());
                scene.sun(toLight, rd::LightMobility::kStationary, rd::ShadowMode::kCached);
                scene.camera.setPosition({0.0f, 6.0f, 8.0f});
                scene.camera.setOrientation(glm::normalize(glm::vec3(0.0f, -6.0f, -8.0f)));
                scene.frame();
                scene.frame();
                Run run;
                for (int i = 0; i < 10; ++i)
                {
                    scene.camera.move({0.021f, 0.0f, -0.017f}); // moins d'un texel de la cascade proche par image
                    const rd::ShadowStats s = scene.frame();
                    run.staticRedraws += s.staticRedraws;
                    run.shifts += s.cacheShifts;
                    run.strips += s.stripRedraws;
                    run.updated += s.viewsUpdated;
                }
                run.cached = scene.image();
                // Référence : même caméra, tout redessiné (mode Dynamic).
                scene.sun(toLight, rd::LightMobility::kStationary, rd::ShadowMode::kDynamic);
                scene.frame();
                run.full = scene.image();
                if (cell > 0)
                {
                    // Au-delà de la cellule : le cache est redessiné (nouvelle ancre), une fois, puis de nouveau recopié.
                    scene.sun(toLight, rd::LightMobility::kStationary, rd::ShadowMode::kCached);
                    scene.frame();
                    scene.camera.move({6.0f, 0.0f, 0.0f});
                    CHECK(scene.frame().staticRedraws >= 1);
                    scene.camera.move({0.02f, 0.0f, 0.0f});
                    const rd::ShadowStats s = scene.frame();
                    CHECK(s.staticRedraws == 0);
                    CHECK(s.cacheCopies >= 1);
                }
                scene.gpu.expectNoValidationErrors();
                return run;
            };
            const Run cached = glide(32);
            const Run redrawn = glide(0);
            MESSAGE(std::string(tests::backendName(backend)), " cell 32: ", cached.staticRedraws, " static redraws, ", cached.shifts,
                    " shifted copies, ", cached.strips, " strip redraws, ", cached.updated,
                    " view updates; cell 0: ", redrawn.staticRedraws, " static redraws, ", redrawn.updated, " view updates");
            CHECK(cached.staticRedraws == 0); // la géométrie fixe reste dans le cache
            CHECK(cached.shifts > 0);         // l'atlas suit la caméra (recopie décalée)
            CHECK(cached.strips > 0);
            CHECK(cached.updated == redrawn.updated);
            CHECK(redrawn.staticRedraws >= 10); // avant M10 bis L11 : la cascade proche redessinée à chaque texel
            // Mêmes octets qu'un dessin complet à la même caméra, et que sans cache.
            int differ = 0;
            for (std::size_t i = 0; i < cached.cached.size(); ++i)
            {
                differ += cached.cached[i] != cached.full[i] ? 1 : 0;
            }
            CHECK(differ == 0);
            CHECK(cached.cached == redrawn.cached);
            CHECK(std::count(cached.cached.begin(), cached.cached.end(), 255) <
                  static_cast<std::ptrdiff_t>(cached.cached.size())); // des ombres
        }
    }

    TEST_CASE("M10bis-L11 cascade blending: no seam at the cascade boundary on a plane (PCF, PCSS, two resolutions); off: the same image")
    {
        FOR_EACH_BACKEND(backend)
        {
            const glm::vec3 toLight = glm::normalize(glm::vec3(0.5f, 1.0f, 0.0f));
            struct Variant
            {
                const char *name;
                bool soft;
                bool split;
            };
            for (const Variant variant :
                 {Variant{"PCF", false, false}, Variant{"PCSS", true, false}, Variant{"two resolutions", false, true}})
            {
                INFO(variant.name);
                // Plus grand saut d'une rangée à l'autre le long de la colonne du milieu (droite du sol x = constante, parallèle au bord de
                // l'ombre), pour un fondu `blend`, à `offsets` texels de la cascade 1 du bord (côté éclairé).
                const auto maxJump = [&](float blend, float offset, std::vector<int> *column)
                {
                    rd::ShadowSettings settings = baseSettings();
                    settings.cascadeBlend = blend;
                    settings.softShadows = variant.soft;
                    settings.fadeFraction = 0.05f;
                    constexpr std::uint32_t kSide = 255; // colonne du milieu : x = 127, centre de la vue
                    L11Scene scene(backend, settings, kSide, kSide);
                    REQUIRE(scene.gpu.device);
                    auto g = rd::Mesh::create(*scene.gpu.device, quadData(-100, -100, 100, 100, 0.0f, 1.0f, "ground"));
                    REQUIRE(g.has_value());
                    scene.addReceiver(std::move(*g), scene.probe(false));
                    // Toit à 1 m de x = -60 à 0,5 : bord de l'ombre au sol en x = 0 (soleil vers +x, pente 0,5).
                    auto c = rd::Mesh::create(*scene.gpu.device, quadData(-60.0f, -100.0f, 0.5f, 20.0f, 1.0f, 1.0f, "roof"));
                    REQUIRE(c.has_value());
                    scene.casters.push_back(std::move(*c));
                    REQUIRE(scene.shadows
                                ->addMeshCaster(scene.casters.back(), {{-60.0f, 1.0f, -100.0f}, {0.5f, 1.0f, 20.0f}},
                                                variant.split ? rd::CasterMobility::kMovable : rd::CasterMobility::kStatic)
                                .has_value());
                    scene.sun(toLight, rd::LightMobility::kDynamic, variant.split ? rd::ShadowMode::kCached : rd::ShadowMode::kDynamic,
                              {.splitMoving = variant.split, .sourceAngle = 2.0f});
                    scene.camera.setPosition({0.0f, 3.0f, 0.0f});
                    scene.camera.setOrientation(glm::normalize(glm::vec3(0.0f, -0.35f, -1.0f)));
                    scene.frame();
                    const glm::vec4 params =
                        variant.split ? scene.shadows->gpuData().cascadeMoving[1].params : scene.shadows->gpuData().cascadeParams[1];
                    const float texel1 = params.x;
                    REQUIRE(texel1 > 0.0f);
                    CHECK(params.w == doctest::Approx(blend * 0.5f * 256.0f / 1024.0f).epsilon(1e-3)); // zone en uv : fraction × demi-côté
                    scene.camera.setPosition({offset * texel1, 3.0f, 0.0f});
                    scene.frame();
                    const std::vector<int> img = scene.image();
                    const int last = std::max(scene.pixelOf({offset * texel1, 0.0f, -25.0f}).y, 0); // avant le fondu de la portée
                    int jump = 0;
                    std::vector<int> values;
                    for (int y = static_cast<int>(kSide) - 1; y > last; --y)
                    {
                        values.push_back(img[static_cast<std::size_t>(y) * kSide + 127]);
                    }
                    for (std::size_t i = 1; i < values.size(); ++i)
                    {
                        jump = std::max(jump, std::abs(values[i] - values[i - 1]));
                    }
                    if (column != nullptr)
                    {
                        *column = values;
                    }
                    scene.gpu.expectNoValidationErrors();
                    return jump;
                };
                int seam = 0;
                int blended = 0;
                float worst = 0.0f;
                for (const float offset : {0.5f, 0.75f, 1.0f, 1.5f})
                {
                    const int hard = maxJump(0.0f, offset, nullptr);
                    if (hard > seam)
                    {
                        seam = hard;
                        worst = offset;
                    }
                }
                std::vector<int> hardColumn;
                std::vector<int> softColumn;
                seam = maxJump(0.0f, worst, &hardColumn);
                blended = maxJump(0.2f, worst, &softColumn);
                MESSAGE(std::string(tests::backendName(backend)), " ", std::string(variant.name), ": largest jump along the plane ", seam,
                        " without blending, ", blended, " with a 0.2 blend (", worst, " texels from the edge)");
                CHECK(seam >= 24);          // la couture existe sans fondu
                CHECK(blended * 3 <= seam); // fondue sur la zone de transition
                CHECK(hardColumn.size() == softColumn.size());
                // Hors des zones de fondu, rien ne change : les premières rangées (cascade 0, loin de son bord) sont identiques.
                REQUIRE(hardColumn.size() > 8);
                CHECK(std::equal(hardColumn.begin(), hardColumn.begin() + 8, softColumn.begin()));
            }
        }
    }

    TEST_CASE(
        "M10bis-L11 contact shadows: dark where the march toward the light meets an object, lit elsewhere; off: nothing; needs the depth")
    {
        FOR_EACH_BACKEND(backend)
        {
            const glm::vec3 toLight = glm::normalize(glm::vec3(0.0f, 1.0f, -1.0f)); // derrière le pavé : son ombre tombe vers la caméra
            const auto render = [&](bool contact, bool depthTexture, rd::ShadowStats *stats)
            {
                rd::ShadowSettings settings = baseSettings();
                settings.contactShadows = contact;
                settings.contactLength = 0.5f;
                L11Scene scene(backend, settings, 160, 120);
                REQUIRE(scene.gpu.device);
                scene.renderer->setDepthAsTextureEnabled(depthTexture);
                // Le vrai matériau récepteur (mesh.frag avec OROSMO_SHADOWS et les définitions des plugins : OROSMO_CONTACT_SHADOWS).
                auto program = scene.shadows->receiverProgramWith(scene.renderer->shaderDefines());
                REQUIRE(program.has_value());
                auto g = rd::Mesh::create(*scene.gpu.device, quadData(-5, -5, 5, 5, 0.0f, 0.8f, "ground"));
                REQUIRE(g.has_value());
                scene.addReceiver(std::move(*g), *program);
                // Pavé de 0,5 m posé au sol, dessiné (dans la profondeur) mais PAS caster : seule l'ombre de contact peut l'ombrer.
                rd::MeshBuilder builder(rd::MeshLayout::kColored);
                builder.addBox(glm::vec3(0.25f), glm::vec4(0.8f, 0.8f, 0.8f, 1.0f), glm::vec3(0.0f, 0.25f, 0.0f));
                auto box = builder.create(*scene.gpu.device);
                REQUIRE(box.has_value());
                scene.addReceiver(std::move(*box), *program);
                scene.sun(toLight, rd::LightMobility::kDynamic, rd::ShadowMode::kDynamic);
                scene.camera.setPosition({0.0f, 1.5f, 2.5f});
                scene.camera.setOrientation(glm::normalize(glm::vec3(0.0f, -1.3f, -2.5f)));
                scene.frame();
                scene.frame();
                const rd::ShadowStats s = scene.frame(); // la profondeur de l'image précédente est relue
                if (stats != nullptr)
                {
                    *stats = s;
                }
                CHECK(std::ranges::any_of(scene.shadows->shaderDefines(),
                                          [](const rd::Define &define) { return define.first == "OROSMO_CONTACT_SHADOWS"; }) == contact);
                const std::vector<int> img = scene.image();
                const auto at = [&](const glm::vec3 &p)
                {
                    const glm::ivec2 px = scene.pixelOf(p);
                    REQUIRE(px.x >= 0);
                    REQUIRE(px.y >= 0);
                    REQUIRE(px.x < 160);
                    REQUIRE(px.y < 120);
                    return img[static_cast<std::size_t>(px.y) * 160 + static_cast<std::size_t>(px.x)];
                };
                scene.gpu.expectNoValidationErrors();
                // Sol juste devant le pavé (12 cm : la marche vers la lumière touche sa face avant à 12 cm de haut), sur le côté, plus
                // loin.
                return std::array<int, 4>{at({0.0f, 0.0f, 0.37f}), at({-0.1f, 0.0f, 0.3f}), at({1.2f, 0.0f, 0.37f}),
                                          at({0.0f, 0.0f, 1.3f})};
            };
            rd::ShadowStats on{};
            rd::ShadowStats noDepth{};
            const std::array<int, 4> off = render(false, true, nullptr);
            const std::array<int, 4> contact = render(true, true, &on);
            const std::array<int, 4> withoutDepth = render(true, false, &noDepth);
            MESSAGE(std::string(tests::backendName(backend)), " contact shadows: in front of the box ", off[0], " -> ", contact[0], ", ",
                    off[1], " -> ", contact[1], "; beside ", off[2], " -> ", contact[2], "; farther ", off[3], " -> ", contact[3]);
            CHECK(on.contactShadows);
            CHECK_FALSE(noDepth.contactShadows);
            CHECK(contact[0] * 10 < off[0] * 6); // ombre de contact : il ne reste que l'ambiante
            CHECK(contact[1] * 10 < off[1] * 6);
            CHECK(std::abs(contact[2] - off[2]) <= 1); // ailleurs : rien
            CHECK(std::abs(contact[3] - off[3]) <= 1);
            CHECK(std::abs(off[0] - off[3]) <=
                  2); // éteintes : le pavé ne fait aucune ombre (il n'est pas caster), sol éclairé comme plus loin
            for (std::size_t i = 0; i < 4; ++i)
            {
                CHECK(std::abs(withoutDepth[i] - off[i]) <= 1); // sans profondeur lisible : refusées proprement, rien ne change
            }
        }
    }

    TEST_CASE(
        "G1450 contact shadows before the scene: the picture of the march in the scene, in the frame itself; a draw outside the depth "
        "prepass brings the old march back")
    {
        FOR_EACH_BACKEND(backend)
        {
            const glm::vec3 toLight = glm::normalize(glm::vec3(0.35f, 0.9f, -1.0f));
            const auto prepare = [&](L11Scene &scene, bool outside)
            {
                REQUIRE(scene.gpu.device);
                scene.renderer->setDepthAsTextureEnabled(true);
                scene.outsidePrepass = outside;
                scene.sun(toLight, rd::LightMobility::kDynamic, rd::ShadowMode::kDynamic);
                auto program = scene.shadows->receiverProgramWith(scene.renderer->shaderDefines());
                REQUIRE(program.has_value());
                auto g = rd::Mesh::create(*scene.gpu.device, quadData(-6, -6, 6, 6, 0.0f, 0.8f, "ground"));
                REQUIRE(g.has_value());
                scene.addReceiver(std::move(*g), *program);
                // Dessinés mais pas casters : toute ombre vue est une ombre de contact. Pavés de toutes tailles, un penché, une sphère.
                rd::MeshBuilder builder(rd::MeshLayout::kColored);
                const glm::vec4 grey(0.8f, 0.8f, 0.8f, 1.0f);
                for (int i = 0; i < 24; ++i)
                {
                    const float side = 0.03f + 0.012f * static_cast<float>(i % 9);
                    const float x = -1.5f + 0.6f * static_cast<float>(i % 6);
                    const float z = -1.6f + 0.7f * static_cast<float>(i / 6);
                    builder.addBox(glm::vec3(side, side * (1.0f + static_cast<float>(i % 3)), side), grey,
                                   glm::vec3(x, side * (1.0f + static_cast<float>(i % 3)), z));
                }
                auto boxes = builder.create(*scene.gpu.device);
                REQUIRE(boxes.has_value());
                scene.addReceiver(std::move(*boxes), *program);
                rd::MeshBuilder round(rd::MeshLayout::kColored);
                round.addSphere(glm::vec3(0.25f), grey, glm::vec3(0.5f, 0.24f, 0.9f));
                auto sphere = round.create(*scene.gpu.device);
                REQUIRE(sphere.has_value());
                scene.addReceiver(std::move(*sphere), *program);
            };
            // Les programmes suivent les définitions du renderer, comme ceux d'une application (`shaderDefines` après l'image).
            const auto settle = [](L11Scene &scene)
            {
                for (int i = 0; i < 2; ++i)
                {
                    auto program = scene.shadows->receiverProgramWith(scene.renderer->shaderDefines());
                    REQUIRE(program.has_value());
                    for (rd::Mesh &m : scene.receivers)
                    {
                        m.setProgram(*program);
                    }
                    scene.frame();
                }
                return scene.frame();
            };
            const auto passes = [](const L11Scene &scene, const char *name)
            { return std::ranges::count(scene.renderer->renderGraph().executionOrder(), name); };
            struct View
            {
                glm::vec3 eye;
                glm::vec3 target;
                bool orthographic = false;
            };
            const std::array<View, 5> views{{{{0.0f, 1.5f, 2.5f}, {0.0f, 0.0f, 0.0f}},
                                             {{0.3f, 0.35f, 2.2f}, {0.0f, 0.1f, 0.0f}},
                                             {{-1.2f, 0.25f, 0.4f}, {0.5f, 0.0f, 0.2f}},
                                             {{0.0f, 5.0f, 0.01f}, {0.0f, 0.0f, 0.0f}},
                                             {{2.0f, 2.0f, 2.0f}, {0.0f, 0.0f, 0.0f}, true}}};
            rd::ShadowSettings settings = baseSettings();
            settings.contactShadows = true;
            settings.halfResolution = true;
            const auto look = [&](L11Scene &scene, const View &view)
            {
                if (view.orthographic)
                {
                    scene.camera.setOrthographic(3.0f);
                }
                scene.camera.setPosition(view.eye);
                scene.camera.setOrientation(glm::normalize(view.target - view.eye));
            };
            // Une scène à la fois : un seul contexte OpenGL est actif par fil.
            std::vector<std::vector<int>> without;
            {
                rd::ShadowSettings none = settings;
                none.contactShadows = false;
                L11Scene scene(backend, none, 320, 243);
                prepare(scene, false);
                for (const View &view : views)
                {
                    look(scene, view);
                    settle(scene);
                    without.push_back(scene.image());
                }
                scene.gpu.expectNoValidationErrors();
            }
            std::vector<std::vector<int>> old;
            {
                L11Scene scene(backend, settings, 320, 243);
                prepare(scene, true);
                for (const View &view : views)
                {
                    look(scene, view);
                    CHECK(settle(scene).contactShadows);
                    CHECK(passes(scene, "shadow.contact.depth") == 1);
                    CHECK(passes(scene, "shadow.contact") == 0);
                    old.push_back(scene.image());
                }
                scene.gpu.expectNoValidationErrors();
            }
            L11Scene mask(backend, settings, 320, 243);
            prepare(mask, false);
            for (std::size_t v = 0; v < views.size(); ++v)
            {
                INFO("view ", v);
                look(mask, views[v]);
                CHECK(mask.frame().contactShadows);
                const std::vector<int> now = mask.image();
                CHECK(passes(mask, "shadow.contact.tiles") == 1);
                CHECK(passes(mask, "shadow.contact") == 1);
                CHECK(passes(mask, "shadow.contact.depth") == 0); // plus de recopie de la profondeur
                std::size_t apart = 0;
                std::size_t dark = 0;
                for (std::size_t i = 0; i < now.size(); ++i)
                {
                    apart += std::abs(now[i] - old[v][i]) > 2 ? 1u : 0u;
                    dark += without[v][i] - old[v][i] > 10 ? 1u : 0u;
                }
                MESSAGE(std::string(tests::backendName(backend)), " view ", v, ": ", dark, " pixels in a contact shadow, ", apart,
                        " differ from the march in the scene");
                CHECK(dark > 100); // la vue contient des ombres de contact
                CHECK(apart <= 8); // départ et normale arrondis autrement : quelques pixels au seuil d'un pas
                // Pas de retard : la première image de cette vue est celle d'une image de plus.
                mask.frame();
                CHECK(mask.image() == now);
            }

            // Le premier dessin absent de la pré-passe : cette image garde le masque et recopie la profondeur, la suivante la relit.
            const auto has = [&](const char *name)
            { return std::ranges::any_of(mask.shadows->shaderDefines(), [&](const rd::Define &d) { return d.first == name; }); };
            CHECK(has("OROSMO_CONTACT_MASK"));
            mask.outsidePrepass = true;
            CHECK(mask.frame().contactShadows);
            CHECK(passes(mask, "shadow.contact") == 1);
            CHECK(passes(mask, "shadow.contact.depth") == 1);
            CHECK_FALSE(has("OROSMO_CONTACT_MASK"));
            CHECK(has("OROSMO_CONTACT_SHADOWS"));
            mask.frame(); // programmes d'avant : aucun masque à lire, pas d'erreur
            CHECK(settle(mask).contactShadows);
            CHECK(passes(mask, "shadow.contact") == 0);
            CHECK(mask.image() == old.back());

            // Programme imposé compilé en pleine résolution, puis demi-résolution allumée : ses ombres de contact ne reviennent qu'une fois
            // rechargé (`shaderDefines` a changé), mais il est dessiné sans erreur d'ici là.
            mask.outsidePrepass = false;
            rd::ShadowSettings full = settings;
            full.halfResolution = false;
            REQUIRE(mask.shadows->setSettings(full).has_value());
            CHECK(settle(mask).contactShadows);
            REQUIRE(mask.shadows->setSettings(settings).has_value());
            mask.frame();
            mask.frame();
            CHECK(passes(mask, "shadow.contact") == 1);
            CHECK(settle(mask).contactShadows);
            mask.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("G1450 a program compiled without the contact mask is drawn even when no depth was ever copied")
    {
        FOR_EACH_BACKEND(backend)
        {
            rd::ShadowSettings settings = baseSettings();
            settings.contactShadows = true;
            settings.halfResolution = true;
            L11Scene scene(backend, settings, 96, 64);
            REQUIRE(scene.gpu.device);
            scene.renderer->setDepthAsTextureEnabled(true);
            scene.sun(glm::normalize(glm::vec3(0.35f, 0.9f, -1.0f)), rd::LightMobility::kDynamic, rd::ShadowMode::kDynamic);
            // Les définitions de la scène, sans le masque : le programme lit la profondeur recopiée, que rien n'a encore écrite.
            std::vector<rd::Define> defines = scene.renderer->shaderDefines();
            CHECK(std::erase_if(defines, [](const rd::Define &d) { return d.first == "OROSMO_CONTACT_MASK"; }) == 1);
            auto ground = rd::Mesh::create(*scene.gpu.device, quadData(-6, -6, 6, 6, 0.0f, 0.8f, "ground"));
            REQUIRE(ground.has_value());
            auto program = scene.shadows->receiverProgramWith(defines);
            REQUIRE(program.has_value());
            CHECK(std::ranges::any_of((*program)->reflection().bindings,
                                      [](const ReflectedBinding &b) { return b.set == 0 && b.binding == rd::kContactDepthBinding; }));
            scene.addReceiver(std::move(*ground), *program);
            scene.camera.setPosition({0.0f, 1.5f, 2.5f});
            scene.camera.setOrientation(glm::normalize(glm::vec3(0.0f, -1.5f, -2.5f)));
            scene.frame();
            scene.frame();
            CHECK(std::ranges::count(scene.renderer->renderGraph().executionOrder(), "shadow.contact.depth") == 0);
            const std::vector<int> image = scene.image();
            CHECK(*std::ranges::max_element(image) > 60); // le sol est dessiné
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("M10bis-L11 journal images: the same camera without and with contact shadows (OROSMO_L11_IMAGE_DIR)")
    {
        const char *dir = std::getenv("OROSMO_L11_IMAGE_DIR");
        if (dir == nullptr || *dir == '\0')
        {
            MESSAGE("OROSMO_L11_IMAGE_DIR not set: no image written");
            return;
        }
        FOR_EACH_BACKEND(backend)
        {
            // Petits objets posés au sol (casters) sous un soleil rasant, cascades de 512 texels : la carte d'ombre perd le pied des
            // objets fins (biais, taille du texel), l'ombre de contact le rend.
            const auto render = [&](bool contact, const fs::path &path)
            {
                rd::ShadowSettings settings;
                settings.cascadeResolution = 512;
                settings.cascadeUpdateInterval = {1, 1, 1, 1};
                settings.contactShadows = contact;
                L11Scene scene(backend, settings, 960, 540);
                REQUIRE(scene.gpu.device);
                scene.renderer->setDepthAsTextureEnabled(true);
                auto program = scene.shadows->receiverProgramWith(scene.renderer->shaderDefines());
                REQUIRE(program.has_value());
                auto g = rd::Mesh::create(*scene.gpu.device, quadData(-20, -20, 20, 20, 0.0f, 0.8f, "ground"));
                REQUIRE(g.has_value());
                scene.addReceiver(std::move(*g), *program);
                rd::MeshBuilder builder(rd::MeshLayout::kColored);
                builder.addBox(glm::vec3(0.25f), glm::vec4(0.85f, 0.45f, 0.35f, 1.0f), glm::vec3(-0.6f, 0.25f, 0.0f));
                builder.addBox(glm::vec3(0.4f, 0.015f, 0.12f), glm::vec4(0.55f, 0.65f, 0.85f, 1.0f), glm::vec3(0.45f, 0.015f, 0.2f));
                for (int i = 0; i < 5; ++i)
                {
                    builder.addBox(glm::vec3(0.03f), glm::vec4(0.9f, 0.85f, 0.4f, 1.0f),
                                   glm::vec3(-0.2f + 0.12f * static_cast<float>(i), 0.03f, 0.6f));
                }
                auto objects = builder.create(*scene.gpu.device);
                REQUIRE(objects.has_value());
                scene.casters.push_back(std::move(*objects));
                REQUIRE(scene.shadows->addMeshCaster(scene.casters.back(), rd::Aabb::empty(), rd::CasterMobility::kStatic).has_value());
                // Les objets sont aussi dessinés (dans la profondeur et à l'écran) avec le matériau récepteur.
                rd::MeshBuilder visible(rd::MeshLayout::kColored);
                visible.addBox(glm::vec3(0.25f), glm::vec4(0.85f, 0.45f, 0.35f, 1.0f), glm::vec3(-0.6f, 0.25f, 0.0f));
                visible.addBox(glm::vec3(0.4f, 0.015f, 0.12f), glm::vec4(0.55f, 0.65f, 0.85f, 1.0f), glm::vec3(0.45f, 0.015f, 0.2f));
                for (int i = 0; i < 5; ++i)
                {
                    visible.addBox(glm::vec3(0.03f), glm::vec4(0.9f, 0.85f, 0.4f, 1.0f),
                                   glm::vec3(-0.2f + 0.12f * static_cast<float>(i), 0.03f, 0.6f));
                }
                auto drawn = visible.create(*scene.gpu.device);
                REQUIRE(drawn.has_value());
                scene.addReceiver(std::move(*drawn), *program);
                scene.sun(glm::normalize(glm::vec3(0.35f, 0.55f, -1.0f)), rd::LightMobility::kDynamic, rd::ShadowMode::kDynamic);
                scene.camera.setPosition({0.0f, 0.9f, 2.2f});
                scene.camera.setOrientation(glm::normalize(glm::vec3(0.0f, -0.9f, -2.0f)));
                scene.frame();
                scene.frame();
                scene.frame();
                CHECK(rd::savePng(*scene.gpu.device, scene.out, path).has_value());
                scene.gpu.expectNoValidationErrors();
            };
            const fs::path base = fs::path(dir) / tests::backendName(backend);
            fs::create_directories(base);
            render(false, base / "contact-avant.png");
            render(true, base / "contact-apres.png");
            MESSAGE("images written to ", base.string());
        }
    }

    TEST_CASE("M10bis-L11 GPU cost: scene pass at 1280x720 without and with cascade blending and contact shadows (GPU timers)")
    {
        FOR_EACH_BACKEND(backend)
        {
            rd::ShadowSettings settings;
            settings.cascadeUpdateInterval = {1, 1, 1, 1};
            constexpr std::uint32_t kWidth = 1280;
            constexpr std::uint32_t kHeight = 720;
            L11Scene scene(backend, settings, kWidth, kHeight);
            REQUIRE(scene.gpu.device);
            if (!scene.gpu.device->capabilities().timestampQueries)
            {
                MESSAGE("no timestamp queries: cost not measured");
                continue;
            }
            scene.renderer->setDepthAsTextureEnabled(true);
            scene.casters.push_back(boxGrid(*scene.gpu.device, 6, 2.0f));
            REQUIRE(scene.shadows->addMeshCaster(scene.casters.back(), rd::Aabb::empty(), rd::CasterMobility::kStatic).has_value());
            scene.sun(glm::normalize(glm::vec3(0.4f, 1.0f, 0.3f)), rd::LightMobility::kDynamic, rd::ShadowMode::kDynamic);
            scene.camera.setPosition({0.0f, 5.0f, 12.0f});
            scene.camera.setOrientation(glm::normalize(glm::vec3(0.0f, -5.0f, -12.0f)));
            rd::ProfilerGpuTimerFactory timers(*scene.gpu.device);
            orosmo::core::Profiler::SetGpuTimerFactory(&timers);
            const std::string prefix = scene.renderer->renderGraph().profilePrefix();
            struct Variant
            {
                const char *name;
                float blend;
                bool contact;
                std::uint32_t steps;
            };
            for (const Variant v : {Variant{"base", 0.0f, false, 12}, Variant{"cascade blend 0.1", 0.1f, false, 12},
                                    Variant{"contact 12 steps", 0.0f, true, 12}, Variant{"contact 24 steps", 0.0f, true, 24},
                                    Variant{"base again", 0.0f, false, 12}})
            {
                rd::ShadowSettings s = scene.shadows->settings();
                s.cascadeBlend = v.blend;
                s.contactShadows = v.contact;
                s.contactSteps = v.steps;
                REQUIRE(scene.shadows->setSettings(s).has_value());
                // Programmes récepteurs recompilés avec les définitions de l'image (OROSMO_CONTACT_SHADOWS ou non).
                auto program = scene.shadows->receiverProgramWith(scene.renderer->shaderDefines());
                REQUIRE(program.has_value());
                scene.receivers.clear();
                auto g = rd::Mesh::create(*scene.gpu.device, quadData(-30, -30, 30, 30, 0.0f, 0.8f, "ground"));
                REQUIRE(g.has_value());
                scene.addReceiver(std::move(*g), *program);
                scene.addReceiver(boxGrid(*scene.gpu.device, 6, 2.0f), *program);
                std::vector<double> scenePass;
                std::vector<double> copyPass;
                const int frames = tests::measuredFrames(24, 8);
                for (int i = 0; i < frames; ++i)
                {
                    scene.gpu.run(
                        [&](CommandEncoder &e)
                        {
                            timers.setEncoder(&e);
                            REQUIRE(scene.renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                            REQUIRE(scene.renderer->setCamera(scene.camera).has_value());
                            for (rd::Mesh &m : scene.receivers)
                            {
                                REQUIRE(scene.renderer->drawMesh(m, scene.camera).has_value());
                            }
                            REQUIRE(scene.renderer->endFrame({scene.out, Format::kRGBA8Unorm, {kWidth, kHeight}}).has_value());
                            timers.setEncoder(nullptr);
                        });
                    REQUIRE(scene.gpu.device->present().has_value());
                    scene.gpu.device->waitIdle();
                    orosmo::core::Profiler::Process();
                    if (i >= 4)
                    {
                        const auto t = orosmo::core::Profiler::GetLastTime(prefix + "scene");
                        if (t.count() > 0)
                        {
                            scenePass.push_back(std::chrono::duration<double, std::milli>(t).count());
                        }
                        const auto c = orosmo::core::Profiler::GetLastTime(prefix + "shadow.contact.depth");
                        if (v.contact && c.count() > 0)
                        {
                            copyPass.push_back(std::chrono::duration<double, std::milli>(c).count());
                        }
                    }
                }
                REQUIRE_FALSE(scenePass.empty());
                std::sort(scenePass.begin(), scenePass.end());
                std::sort(copyPass.begin(), copyPass.end());
                MESSAGE(
                    std::string(tests::backendName(backend)), " 1280x720, ", std::string(v.name), ": scene pass median ",
                    scenePass[scenePass.size() / 2], " ms, min ", scenePass.front(), " ms",
                    (copyPass.empty() ? std::string() : ", depth copy median " + std::to_string(copyPass[copyPass.size() / 2]) + " ms"));
            }
            orosmo::core::Profiler::ClearGpuQueries();
            orosmo::core::Profiler::SetGpuTimerFactory(nullptr);
            CHECK(scene.gpu.device->validationErrorCount() == 0);
        }
    }
}
