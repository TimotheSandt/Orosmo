// M10 L4 (REN-09) : pénombre variable (PCSS). Partie CPU (formules de la pénombre, moyenne des bloqueurs de la recherche (M10 L4b),
// disque de Vogel, bande de garde des faces de cube, taille de la source) sans GPU ; partie GPU (ShadowFeature et shadow_receiver.glsl)
// sur chaque backend : la pénombre a la largeur que donne la profondeur moyenne des bloqueurs, s'élargit avec la distance au bloqueur
// et avec la taille de la source (projecteur, soleil, lumière de surface), chaque lumière garde sa taille, une ponctuelle ne fuit pas
// aux arêtes du cube, éteinte rien ne change, coût GPU mesuré par les minuteries du profileur.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/gpu_fixture.hpp"

#include <orosmo/core/profiler.hpp>
#include <orosmo/renderer/area_light.hpp>
#include <orosmo/renderer/camera.hpp>
#include <orosmo/renderer/gpu_timer.hpp>
#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/mesh.hpp>
#include <orosmo/renderer/mesh_builder.hpp>
#include <orosmo/renderer/scene_renderer.hpp>
#include <orosmo/renderer/shadow_feature.hpp>
#include <orosmo/renderer/shadows.hpp>

#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <span>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace rd = orosmo::renderer;

TEST_SUITE("shadows-pcss")
{
    TEST_CASE("PCSS penumbra: perspective and orthographic formulas, their inverses, wider with the blocker distance and the source size")
    {
        const float texelAt1m = 0.01f;
        // Projecteur à 8 m du sol, source de 0,5 m de rayon, bloqueur à 4 m de la lumière : 0,5 m de demi-pénombre au sol, soit
        // 0,5 / (0,01 × 8) = 6,25 texels.
        CHECK(rd::pcssPerspectivePenumbra(0.5f, 8.0f, 4.0f, texelAt1m) == doctest::Approx(6.25f));
        CHECK(rd::pcssPerspectiveBlocker(0.5f, 8.0f, 6.25f, texelAt1m) == doctest::Approx(4.0f));
        CHECK(rd::pcssPerspectiveBlocker(0.5f, 8.0f, 0.0f, texelAt1m) == doctest::Approx(8.0f)); // pénombre nulle : au récepteur
        // Plus le bloqueur est loin du récepteur, plus la pénombre est large ; de même avec la taille de la source.
        float previous = 0.0f;
        for (const float blocker : {7.5f, 6.0f, 4.0f, 2.0f, 1.0f})
        {
            const float w = rd::pcssPerspectivePenumbra(0.5f, 8.0f, blocker, texelAt1m);
            CHECK(w > previous);
            CHECK(rd::pcssPerspectiveBlocker(0.5f, 8.0f, w, texelAt1m) == doctest::Approx(blocker).epsilon(1e-4));
            previous = w;
        }
        CHECK(rd::pcssPerspectivePenumbra(1.0f, 8.0f, 4.0f, texelAt1m) ==
              doctest::Approx(2.0f * rd::pcssPerspectivePenumbra(0.5f, 8.0f, 4.0f, texelAt1m)));
        // Aucune pénombre : source ponctuelle, bloqueur derrière le récepteur ou confondu avec lui.
        CHECK(rd::pcssPerspectivePenumbra(0.0f, 8.0f, 4.0f, texelAt1m) == 0.0f);
        CHECK(rd::pcssPerspectivePenumbra(0.5f, 8.0f, 8.0f, texelAt1m) == 0.0f);
        CHECK(rd::pcssPerspectivePenumbra(0.5f, 8.0f, 9.0f, texelAt1m) == 0.0f);
        CHECK(rd::pcssPerspectiveBlocker(0.0f, 8.0f, 3.0f, texelAt1m) == 8.0f);

        // Soleil : demi-angle de 5 degrés, texel de 5 cm, bloqueur à 4 m au-dessus : tan(5°) × 4 / 0,05 texels.
        const float tan5 = std::tan(glm::radians(5.0f));
        CHECK(rd::pcssOrthoPenumbra(tan5, 4.0f, 0.05f) == doctest::Approx(tan5 * 80.0f));
        CHECK(rd::pcssOrthoHeight(tan5, tan5 * 80.0f, 0.05f) == doctest::Approx(4.0f));
        CHECK(rd::pcssOrthoPenumbra(tan5, 1.0f, 0.05f) < rd::pcssOrthoPenumbra(tan5, 4.0f, 0.05f));
        CHECK(rd::pcssOrthoPenumbra(2.0f * tan5, 4.0f, 0.05f) > rd::pcssOrthoPenumbra(tan5, 4.0f, 0.05f));
        CHECK(rd::pcssOrthoPenumbra(0.0f, 4.0f, 0.05f) == 0.0f);
        CHECK(std::isinf(rd::pcssOrthoHeight(0.0f, 3.0f, 0.05f)));
    }

    TEST_CASE("PCSS blocker search (M10 L4b): average depth of the blockers read in the atlas; none : lit ; perspective depth read back")
    {
        // Profondeur de l'atlas d'un projecteur (celle que compare le récepteur) et retour à la distance : aller-retour exact.
        const float nearPlane = 0.5f;
        const float farPlane = 20.0f;
        const auto atlasDepth = [&](float d) { return farPlane * (d - nearPlane) / (d * (farPlane - nearPlane)); };
        for (const float d : {0.5f, 1.0f, 4.0f, 7.9f, 19.0f})
        {
            CHECK(rd::pcssPerspectiveLinearDepth(atlasDepth(d), nearPlane, farPlane) == doctest::Approx(d).epsilon(1e-5));
        }
        CHECK(rd::pcssPerspectiveLinearDepth(0.0f, nearPlane, farPlane) == doctest::Approx(nearPlane));
        CHECK(rd::pcssPerspectiveLinearDepth(1.0f, nearPlane, farPlane) == doctest::Approx(farPlane));

        // Un bloqueur plan à 4 m au-dessus d'un récepteur à 8 m : sa profondeur exacte (plus de pas de dichotomie).
        const std::vector<glm::vec2> plane = {{4.0f, 8.0f}, {4.0f, 8.0f}, {8.0f, 8.0f}, {4.0f, 8.0f}};
        REQUIRE(rd::pcssAverageBlockerDepth(plane).has_value());
        CHECK(*rd::pcssAverageBlockerDepth(plane) == doctest::Approx(4.0f));
        // Deux bloqueurs, 70 % à 2 m et 30 % à 6 m : la moyenne (3,2 m), pas la médiane (2 m).
        std::vector<glm::vec2> two(7, glm::vec2(2.0f, 8.0f));
        two.insert(two.end(), 3, glm::vec2(6.0f, 8.0f));
        CHECK(*rd::pcssAverageBlockerDepth(two) == doctest::Approx(3.2f));
        // Les échantillons éclairés (lus derrière le récepteur ou à sa profondeur) ne comptent pas dans la moyenne.
        const std::vector<glm::vec2> half = {{5.0f, 8.0f}, {9.0f, 8.0f}, {8.0f, 8.0f}, {3.0f, 8.0f}};
        CHECK(*rd::pcssAverageBlockerDepth(half) == doctest::Approx(4.0f));
        // Récepteur incliné : chaque échantillon a sa propre profondeur de récepteur (plan sous lui).
        const std::vector<glm::vec2> slope = {{6.0f, 7.0f}, {6.0f, 5.0f}, {2.0f, 9.0f}};
        CHECK(*rd::pcssAverageBlockerDepth(slope) == doctest::Approx(4.0f));
        // Aucun bloqueur : éclairé (le shader sort sans filtrer) ; aucune lecture non plus.
        CHECK_FALSE(rd::pcssAverageBlockerDepth(std::vector<glm::vec2>{{9.0f, 8.0f}, {8.0f, 8.0f}}).has_value());
        CHECK_FALSE(rd::pcssAverageBlockerDepth(std::span<const glm::vec2>{}).has_value());

        // Chaîne complète d'un projecteur, comme le shader : profondeurs de l'atlas comparées à celle du récepteur, moyenne des
        // bloqueurs relus en distance, pénombre de la formule. Source de 0,5 m, récepteur à 8 m, bloqueurs à 3 et 5 m (moitié chacun).
        const float radius = 0.5f;
        const float texelAt1m = 0.01f;
        const float receiver = 8.0f;
        std::vector<glm::vec2> chain;
        for (const float stored : {atlasDepth(3.0f), atlasDepth(5.0f), atlasDepth(9.0f), atlasDepth(3.0f), atlasDepth(5.0f)})
        {
            if (stored < atlasDepth(receiver)) // la comparaison du shader, dans l'atlas
            {
                chain.emplace_back(rd::pcssPerspectiveLinearDepth(stored, nearPlane, farPlane), receiver);
            }
        }
        REQUIRE(chain.size() == 4u);
        const float average = *rd::pcssAverageBlockerDepth(chain);
        CHECK(average == doctest::Approx(4.0f).epsilon(1e-4));
        CHECK(rd::pcssPerspectivePenumbra(radius, receiver, average, texelAt1m) == doctest::Approx(6.25f).epsilon(1e-3));
        // Rayon du filtre : au moins celui du PCF, au plus le maximum.
        CHECK(rd::pcssFilterRadius(0.2f, 1.0f, 8.0f) == 1.0f);
        CHECK(rd::pcssFilterRadius(5.0f, 1.0f, 8.0f) == 5.0f);
        CHECK(rd::pcssFilterRadius(50.0f, 1.0f, 8.0f) == 8.0f);
        CHECK(rd::pcssFilterRadius(std::nanf(""), 1.0f, 8.0f) == 1.0f);
    }

    TEST_CASE("PCSS kernel: Vogel disk inside the unit disk and evenly spread; the kernel of a cube face stays in its guard band")
    {
        for (const std::uint32_t count : {4u, 8u, 16u, 32u, 64u})
        {
            glm::vec2 mean(0.0f);
            float nearest = 1.0f;
            for (std::uint32_t i = 0; i < count; ++i)
            {
                const glm::vec2 s = rd::vogelDiskSample(i, count, 0.7f);
                CHECK(glm::length(s) <= 1.0f + 1e-6f);
                mean += s / static_cast<float>(count);
                for (std::uint32_t j = 0; j < i; ++j)
                {
                    nearest = std::min(nearest, glm::length(s - rd::vogelDiskSample(j, count, 0.7f)));
                }
            }
            CHECK(glm::length(mean) < 0.2f);                              // centré
            CHECK(nearest > 0.5f / std::sqrt(static_cast<float>(count))); // pas d'amas
        }
        // Bande de garde : celle du PCF tant que le PCSS est éteint (L1 inchangé), le rayon maximal du noyau sinon.
        CHECK(rd::pointShadowGuardTexels(1, false, 8.0f) == 3u);
        CHECK(rd::pointShadowGuardTexels(0, false, 32.0f) == 2u);
        CHECK(rd::pointShadowGuardTexels(1, true, 8.0f) == 10u);
        CHECK(rd::pointShadowGuardTexels(3, true, 1.5f) == 5u);
        // Garde réelle d'une face (relue dans la tangente du demi-angle) et noyau borné qui n'en sort pas.
        for (const std::uint32_t resolution : {16u, 64u, 128u, 512u})
        {
            const std::uint32_t guard = rd::pointShadowGuardTexels(1, true, 8.0f);
            const float tanHalf = rd::pointShadowTanHalf(resolution, guard);
            const float real = rd::pointShadowGuardOf(static_cast<float>(resolution), tanHalf);
            CHECK(real == doctest::Approx(std::min(static_cast<float>(guard), resolution * 0.25f)).epsilon(1e-4));
            const float bound = std::min(8.0f, rd::pointShadowKernelBound(real));
            // Le récepteur le plus près du bord est au bord de la région dominante (ndc = 1 / tanHalf) : chaque échantillon du noyau
            // (empreinte bilinéaire comprise, ± 0,5 texel) reste dans la tuile.
            const float n = static_cast<float>(resolution);
            const float edge = 0.5f * n * (1.0f + 1.0f / tanHalf); // texels depuis le bord gauche de la tuile
            CHECK(edge + bound + 0.5f <= n);
            CHECK(n - edge - bound - 0.5f >= 0.0f);
        }
        CHECK(rd::pointShadowKernelBound(1.0f) == 0.0f);
        CHECK(rd::pointShadowGuardOf(128.0f, 1.0f) == 0.0f);
    }

    TEST_CASE("PCSS source size: the sun in degrees, the others in metres, defaults, area lights by their own size")
    {
        const rd::Light sun = rd::directionalLight(glm::vec3(0, 1, 0), glm::vec3(1), 1.0f);
        CHECK(rd::pcssSourceRadius(sun, -1.0f, 10.0f) == doctest::Approx(std::tan(glm::radians(5.0f))));
        CHECK(rd::pcssSourceRadius(sun, 3.0f, -1.0f) == doctest::Approx(std::tan(glm::radians(0.5f * rd::kDefaultSourceAngleDegrees))));
        CHECK(rd::pcssSourceRadius(sun, -1.0f, 0.0f) == 0.0f);
        const rd::Light lamp = rd::pointLight({.position = {0, 2, 0}, .range = 10.0f});
        CHECK(rd::pcssSourceRadius(lamp, 0.5f, 10.0f) == doctest::Approx(0.5f));
        CHECK(rd::pcssSourceRadius(lamp, -1.0f, 10.0f) == doctest::Approx(rd::kDefaultSourceRadius));
        CHECK(rd::pcssSourceRadius(lamp, std::nanf(""), -1.0f) == doctest::Approx(rd::kDefaultSourceRadius));
        const rd::Light rect = rd::rectLight({.width = 2.0f, .height = 0.5f});
        CHECK(rd::pcssSourceRadius(rect, -1.0f, -1.0f) ==
              doctest::Approx(std::sqrt(1.0f / glm::pi<float>()))); // disque de même aire (1 m²)
        CHECK(rd::pcssSourceRadius(rect, 0.2f, -1.0f) == doctest::Approx(0.2f));
        const rd::Light disk = rd::diskLight({.radius = 0.75f});
        CHECK(rd::pcssSourceRadius(disk, -1.0f, -1.0f) == doctest::Approx(0.75f));
    }
}

namespace
{

constexpr std::uint32_t kSize = 128;
constexpr float kView = 4.0f; // largeur vue par la caméra orthographique (m) : 3,1 cm par pixel

fs::path shaderDir() { return tests::repoRoot(__FILE__) / "shaders" / "rhi"; }

std::string readText(const fs::path &path)
{
    std::ifstream in(path);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

// Carré horizontal (normale +Y) à la hauteur y.
rd::MeshData quadData(float x0, float z0, float x1, float z1, float y, const char *name)
{
    rd::MeshData d;
    d.vertices = {x0, y, z0, 0, 1, 0, 1, 1, 1, //
                  x1, y, z0, 0, 1, 0, 1, 1, 1, //
                  x1, y, z1, 0, 1, 0, 1, 1, 1, //
                  x0, y, z1, 0, 1, 0, 1, 1, 1};
    d.indices = {0, 1, 2, 0, 2, 3};
    d.attributeSizes = {3, 3, 3};
    d.name = name;
    return d;
}

// Matériau de test : rouge = visibilité de la lumière 0 telle que la calcule shadow_receiver.glsl, vert = celle de la lumière 1 (1 si
// elle n'existe pas).
constexpr const char *kProbeFs = R"(#version 450
#define OROSMO_SHADOWS 1
layout(location = 0) in vec3 normal;
layout(location = 1) in vec3 crntPos;
layout(location = 2) in vec3 color;
layout(location = 0) out vec4 FragColor;
layout(set = 0, binding = 0, std140) uniform CamBlock { vec3 position; mat4 matrix; } camera;
#include "shadow_receiver.glsl"
void main()
{
    float s = orosmoLightShadow(0, crntPos, normalize(normal), vec3(0.0, 1.0, 0.0), camera.position);
    float t = orosmoLightShadow(1, crntPos, normalize(normal), vec3(0.0, 1.0, 0.0), camera.position);
    FragColor = vec4(s, t, 0.0, 1.0);
}
)";

rd::ShadowSettings pcssSettings(bool soft)
{
    rd::ShadowSettings s;
    s.atlasSize = 1024;
    s.cascadeCount = 2;
    s.cascadeResolution = 256;
    s.maxDistance = 20.0f;
    s.cascadeUpdateInterval = {1, 1, 1, 1};
    s.softShadows = soft;
    s.softMaxRadius = 16.0f;
    s.softRotate = false; // même motif partout : profils déterministes
    return s;
}

struct PcssScene
{
    Gpu gpu;
    std::unique_ptr<rd::ShaderLibrary> library;
    std::unique_ptr<rd::PipelineCache> pipelines;
    std::unique_ptr<rd::SceneRenderer> renderer;
    rd::ShadowFeature *shadows = nullptr;
    rd::LightManager lights;
    rd::Camera camera;
    rd::Mesh probe;
    std::vector<rd::Mesh> casters;
    std::vector<rd::ShadowFeature::CasterId> casterIds;
    TextureHandle out;

    explicit PcssScene(Backend backend, const rd::ShadowSettings &settings) : gpu(backend)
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
        renderer->setLights(&lights);
        shadows->setLights(&lights);
        renderer->setOutputResolution(kSize, kSize);
        camera.setPosition({0.0f, 10.0f, 0.0f});
        camera.setOrientation({0.0f, -1.0f, 0.0f});
        camera.setUp({0.0f, 0.0f, -1.0f}); // haut de l'image : -Z ; droite : +X
        camera.setAspect(kSize, kSize);
        camera.setNearPlane(0.1f);
        camera.setFarPlane(50.0f);
        camera.setOrthographic(kView);
        auto program = library->graphicsFromSource("pcss-visibility", readText(shaderDir() / "mesh.vert"), kProbeFs, {});
        INFO((program ? std::string() : program.error().message));
        REQUIRE(program.has_value());
        auto g = rd::Mesh::create(*gpu.device, quadData(-20, -20, 20, 20, 0.0f, "probe"));
        REQUIRE(g.has_value());
        probe = std::move(*g);
        probe.setProgram(*program);
        probe.setMaterialGroup(shadows->receiverGroup());
        out = gpu.target(Format::kRGBA8Unorm, {kSize, kSize}, "pcss.output");
        casters.reserve(8);
    }
    ~PcssScene() { renderer.reset(); }

    // Demi-plan (x de -3 à 0, z de -2 à 2) à `height` m du sol : son ombre a un bord droit en x = 0 sous une lumière au-dessus de x = 0.
    void edgeCaster(float height)
    {
        for (const rd::ShadowFeature::CasterId id : casterIds)
        {
            shadows->removeCaster(id);
        }
        casterIds.clear();
        auto c = rd::Mesh::create(*gpu.device, quadData(-3, -2, 0, 2, height, "edge"));
        REQUIRE(c.has_value());
        casters.push_back(std::move(*c));
        auto id = shadows->addMeshCaster(casters.back(), {{-3, height, -2}, {0, height, 2}}, rd::CasterMobility::kMovable);
        REQUIRE(id.has_value());
        casterIds.push_back(*id);
    }

    void light(rd::Light light, const rd::LightShadowParams &params)
    {
        light.shadowMode = rd::ShadowMode::kDynamic;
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

    void frame()
    {
        gpu.run(
            [&](CommandEncoder &e)
            {
                REQUIRE(renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                REQUIRE(renderer->setCamera(camera).has_value());
                REQUIRE(renderer->drawMesh(probe, camera).has_value());
                auto r = renderer->endFrame({out, Format::kRGBA8Unorm, {kSize, kSize}});
                INFO((r ? std::string() : r.error().message));
                REQUIRE(r.has_value());
            });
    }

    // Canal `channel` (0 : rouge, lumière 0 ; 1 : vert, lumière 1) de la rangée y.
    std::vector<int> row(int y, std::uint32_t channel = 0)
    {
        TextureCopy c;
        c.offset = {0, y, 0};
        c.size = {kSize, 1, 1};
        auto r = gpu.device->readTexture(out, c);
        INFO((r ? std::string() : r.error().message));
        REQUIRE(r.has_value());
        REQUIRE(r->size() >= kSize * 4);
        std::vector<int> red(kSize);
        for (std::uint32_t x = 0; x < kSize; ++x)
        {
            red[x] = static_cast<int>(static_cast<std::uint8_t>((*r)[x * 4 + channel]));
        }
        return red;
    }

    std::vector<std::vector<int>> image()
    {
        std::vector<std::vector<int>> rows;
        for (std::uint32_t y = 0; y < kSize; ++y)
        {
            rows.push_back(row(static_cast<int>(y)));
        }
        return rows;
    }

    // Visibilité au-dessus du point (x, 0, z) du sol.
    int red(float x, float z)
    {
        const int px = static_cast<int>((x + 0.5f * kView) * kSize / kView);
        const int py = static_cast<int>((z + 0.5f * kView) * kSize / kView);
        return row(py)[static_cast<std::size_t>(std::clamp(px, 0, static_cast<int>(kSize) - 1))];
    }

    // Largeur de la pénombre en travers du bord x = 0 (m) : pixels ni à l'ombre ni éclairés, moyenne de cinq rangées au milieu.
    double penumbra(std::uint32_t channel = 0)
    {
        double sum = 0.0;
        for (const int dy : {-8, -4, 0, 4, 8})
        {
            const std::vector<int> r = row(static_cast<int>(kSize / 2) + dy, channel);
            sum += static_cast<double>(std::count_if(r.begin(), r.end(), [](int v) { return v > 25 && v < 230; }));
        }
        return sum / 5.0 * kView / kSize;
    }
};

rd::Light spotDown() { return rd::spotLight({0, 8, 0}, {0, -1, 0}, {1, 1, 1}, 1.0f, std::cos(glm::radians(40.0f)), 0.95f, 0.0f, 0.0f); }

// M10 L4b : largeur mesurée attendue (m) d'un bord droit flouté par un noyau en disque de demi-largeur `half` (m) : `penumbra()` compte
// les pixels entre 10 % et 90 % d'éclairage ; sous un disque, la part éclairée vaut 1/2 + (t √(1 − t²) + asin t) / π à t demi-largeurs
// du bord, 90 % à t = 0,687 : largeur 2 × 0,687 × half.
double expectedWidth(double half) { return 2.0 * 0.687 * half; }

// Écart admis : un pixel de chaque côté (3,1 cm) et 25 % (disque de 16 échantillons, PCF bilinéaire de chaque échantillon).
bool closeToExpected(double measured, double half)
{
    const double expected = expectedWidth(half);
    return std::abs(measured - expected) <= 0.25 * expected + 2.0 * kView / kSize;
}

} // namespace

TEST_SUITE("renderer/pcss")
{
    TEST_CASE("PCSS spot: the penumbra widens with the distance from the blocker to the ground and with the size of the light")
    {
        FOR_EACH_BACKEND(backend)
        {
            PcssScene scene(backend, pcssSettings(true));
            REQUIRE(scene.gpu.device);
            const auto widths = [&](float height, float sourceRadius)
            {
                scene.edgeCaster(height);
                scene.light(spotDown(), {.maxResolution = 128, .spotNear = 0.5f, .spotRange = 20.0f, .sourceRadius = sourceRadius});
                scene.frame();
                const double w = scene.penumbra();
                // Le centre de l'ombre reste sombre, le côté éclairé reste éclairé.
                CHECK(scene.red(-1.8f, 0.0f) < 10);
                CHECK(scene.red(1.8f, 0.0f) == 255);
                MESSAGE(std::string(tests::backendName(backend)), " spot, blocker ", height, " m, source radius ", sourceRadius,
                        " m : penumbra ", w, " m");
                return w;
            };
            const double low = widths(1.0f, 0.5f);
            const double high = widths(4.0f, 0.5f);
            CHECK(high > low * 2.0); // 0,07 m contre 0,5 m de demi-pénombre (bornée par le PCF près du sol)
            const double small = widths(4.0f, 0.25f);
            const double large = widths(4.0f, 0.75f);
            CHECK(large > small * 1.8); // 0,25 m contre 0,75 m de demi-pénombre
            CHECK(large > high);
            // M10 L4b : la largeur que donne la profondeur du bloqueur (moyenne d'un seul bloqueur plan : la sienne), source × (8 − 4) / 4.
            CHECK(closeToExpected(high, 0.5));
            CHECK(closeToExpected(small, 0.25));
            CHECK(closeToExpected(large, 0.75));
            CHECK(scene.shadows->gpuData().soft.x == 16.0f);
            CHECK(scene.shadows->gpuData().spotSource[0].x == doctest::Approx(0.75f));
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("PCSS sun: wider with the height of the blocker and with the apparent size of the sun (cascades)")
    {
        FOR_EACH_BACKEND(backend)
        {
            PcssScene scene(backend, pcssSettings(true));
            REQUIRE(scene.gpu.device);
            const auto widths = [&](float height, float degrees)
            {
                scene.edgeCaster(height);
                scene.light(rd::directionalLight({0, 1, 0}, {1, 1, 1}, 1.0f), {.sourceAngle = degrees});
                scene.frame();
                const double w = scene.penumbra();
                CHECK(scene.red(-1.8f, 0.0f) < 10);
                CHECK(scene.red(1.8f, 0.0f) == 255);
                MESSAGE(std::string(tests::backendName(backend)), " sun, blocker ", height, " m, ", degrees, " degrees : penumbra ", w,
                        " m");
                return w;
            };
            const double low = widths(1.0f, 10.0f);
            const double high = widths(4.0f, 10.0f);
            CHECK(high > low * 2.0); // tan 5° × 1 m contre × 4 m
            const double narrow = widths(4.0f, 4.0f);
            CHECK(high > narrow * 1.5);
            // M10 L4b : demi-pénombre tan(demi-angle) × hauteur du bloqueur.
            CHECK(closeToExpected(high, std::tan(glm::radians(5.0)) * 4.0));
            CHECK(closeToExpected(narrow, std::tan(glm::radians(2.0)) * 4.0));
            CHECK(scene.shadows->gpuData().softSun.x == doctest::Approx(std::tan(glm::radians(2.0f))));
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("PCSS area light: a larger rectangle casts a wider penumbra (its real size, G910)")
    {
        FOR_EACH_BACKEND(backend)
        {
            PcssScene scene(backend, pcssSettings(true));
            REQUIRE(scene.gpu.device);
            const auto widths = [&](float side)
            {
                scene.edgeCaster(4.0f);
                scene.light(rd::rectLight({.position = {0, 8, 0}, .direction = {0, -1, 0}, .width = side, .height = side, .range = 30.0f}),
                            {.maxResolution = 512, .spotNear = 0.5f, .spotRange = 20.0f});
                scene.frame();
                const double w = scene.penumbra();
                CHECK(scene.red(-1.9f, 0.0f) < 10);
                MESSAGE(std::string(tests::backendName(backend)), " rect ", side, " m : penumbra ", w, " m");
                return w;
            };
            const double small = widths(0.5f);
            const double large = widths(1.5f);
            CHECK(large > small * 1.8);
            // M10 L4b : disque de même aire (rayon côté / √π), bloqueur à mi-hauteur : demi-pénombre égale à ce rayon.
            CHECK(closeToExpected(small, 0.5 / std::sqrt(glm::pi<double>())));
            CHECK(closeToExpected(large, 1.5 / std::sqrt(glm::pi<double>())));
            // Sans PCSS : le bord net d'avant, quelle que soit la taille.
            REQUIRE(scene.shadows->setSettings(pcssSettings(false)).has_value());
            const double hard = widths(1.5f);
            CHECK(hard < small);
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("PCSS per light (M10 L4b): two spots of the same kind with two source sizes give two penumbras in the same frame")
    {
        FOR_EACH_BACKEND(backend)
        {
            PcssScene scene(backend, pcssSettings(true));
            REQUIRE(scene.gpu.device);
            scene.edgeCaster(4.0f);
            // Deux projecteurs au même endroit (lumières 0 et 1, rouge et vert de l'image), chacun sa taille de source.
            scene.light(spotDown(), {.maxResolution = 128, .spotNear = 0.5f, .spotRange = 20.0f, .sourceRadius = 0.25f});
            rd::Light second = spotDown();
            second.shadowMode = rd::ShadowMode::kDynamic;
            scene.lights.addLight(second);
            REQUIRE(scene.lights.upload().has_value());
            scene.shadows->setLightParams(1, {.maxResolution = 128, .spotNear = 0.5f, .spotRange = 20.0f, .sourceRadius = 0.75f});
            scene.frame();
            CHECK(scene.shadows->lightParams(0).sourceRadius == 0.25f);
            CHECK(scene.shadows->lightParams(1).sourceRadius == 0.75f);
            const rd::ShadowGpuData &data = scene.shadows->gpuData();
            REQUIRE(data.atlas.z == 2.0f);
            const glm::vec2 sources(data.spotSource[0].x, data.spotSource[0].y);
            CHECK(((sources == glm::vec2(0.25f, 0.75f)) || (sources == glm::vec2(0.75f, 0.25f))));
            const double first = scene.penumbra(0);
            const double other = scene.penumbra(1);
            MESSAGE(std::string(tests::backendName(backend)), " two spots, same frame : penumbra ", first, " m (0.25 m) and ", other,
                    " m (0.75 m)");
            CHECK(other > first * 1.8);
            CHECK(closeToExpected(first, 0.25));
            CHECK(closeToExpected(other, 0.75));
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("PCSS point light: soft shadows on every face, the kernel bounded in the guard band, lit across the seams (no leak)")
    {
        FOR_EACH_BACKEND(backend)
        {
            rd::ShadowSettings settings = pcssSettings(true);
            settings.atlasSize = 512;
            settings.pointResolution = 128; // six faces de 128 dans l'atlas de 512
            settings.softMaxRadius = 32.0f; // garde de 34 texels demandée, 32 (le quart de la face) accordée
            settings.softRotate = true;
            PcssScene scene(backend, settings);
            REQUIRE(scene.gpu.device);
            scene.camera.setOrthographic(20.0f);
            rd::MeshBuilder builder(rd::MeshLayout::kColored);
            for (const glm::vec3 center :
                 {glm::vec3(0, 1, 0), glm::vec3(3, 1, 0), glm::vec3(-3, 1, 0), glm::vec3(0, 1, 3), glm::vec3(0, 1, -3)})
            {
                builder.addSphere(glm::vec3(0.5f), glm::vec4(1.0f), center);
            }
            auto spheres = builder.create(*scene.gpu.device);
            REQUIRE(spheres.has_value());
            REQUIRE(scene.shadows->addMeshCaster(*spheres, rd::Aabb::empty(), rd::CasterMobility::kStatic).has_value());
            scene.light(rd::pointLight({.position = {0, 2, 0}, .range = 20.0f}),
                        {.spotNear = 0.1f, .spotRange = 20.0f, .sourceRadius = 0.5f});
            scene.frame();
            const rd::ShadowGpuData &data = scene.shadows->gpuData();
            REQUIRE(data.points.x == 1.0f);
            for (std::uint32_t face = 0; face < rd::kPointShadowFaces; ++face)
            {
                CHECK(data.pointFaceParams[face].x == doctest::Approx(rd::pointShadowTanHalf(128, 34)).epsilon(1e-4));
                CHECK(data.pointFaceParams[face].w == doctest::Approx(0.5f));
            }
            const auto at = [&](float x, float z)
            {
                const int px = static_cast<int>((x + 10.0f) * kSize / 20.0f);
                const int py = static_cast<int>((z + 10.0f) * kSize / 20.0f);
                return scene.row(py)[static_cast<std::size_t>(px)];
            };
            if (const char *folder = std::getenv("OROSMO_TEST_DUMP"))
            {
                std::ofstream pgm(fs::path(folder) / ("pcss-point-" + std::string(tests::backendName(backend)) + ".pgm"), std::ios::binary);
                pgm << "P5 " << kSize << " " << kSize << " 255\n";
                for (const std::vector<int> &r : scene.image())
                {
                    for (const int v : r)
                    {
                        pgm.put(static_cast<char>(v));
                    }
                }
            }
            for (const auto &[x, z] : {std::pair{6.0f, 0.0f}, std::pair{-6.0f, 0.0f}, std::pair{0.0f, 6.0f}, std::pair{0.0f, -6.0f}})
            {
                INFO("shadow at ", x, ", ", z);
                CHECK(at(x, z) < 40);
            }
            // Sous la lumière : la boule (rayon 0,5 m) est à 0,5 m de la source (rayon 0,5 m), le sol à 2 m. Vraie ombre : noire (la boule
            // cache tout le disque de la source). Moyenne des bloqueurs (M10 L4b) : la face avant de la boule, 0,5 à 1 m de la lumière,
            // donne un noyau aussi large que l'ombre, qui laisse passer ~20 % (53/255 sur OpenGL et Vulkan ; < 40 avec la médiane de
            // L4). Limite du PCSS classique avec un bloqueur épais et proche de la source : G951, G980.
            INFO("shadow under the light");
            CHECK(at(0.0f, 0.0f) < 64);
            // Arêtes du cube (diagonales), loin des boules : éclairé, aucune lecture dans la tuile voisine de l'atlas. (À 1,5 m de l'axe,
            // la pénombre estimée de la boule du dessous déborde : le haut de la boule, plus près de la lumière, entre dans la
            // recherche ; limite du PCSS, G951.)
            for (const auto &[x, z] :
                 {std::pair{4.0f, 4.0f}, std::pair{-4.0f, 4.0f}, std::pair{4.0f, -4.0f}, std::pair{-4.0f, -4.0f}, std::pair{8.0f, 8.0f},
                  std::pair{-8.0f, -8.0f}, std::pair{2.5f, 2.5f}, std::pair{-2.5f, -2.5f}, std::pair{2.5f, -2.5f}, std::pair{-2.5f, 2.5f}})
            {
                INFO("lit at ", x, ", ", z);
                CHECK(at(x, z) == 255);
            }
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("PCSS off: the same image as the ordinary PCF, whatever the source sizes and the PCSS settings; on then off again too")
    {
        FOR_EACH_BACKEND(backend)
        {
            PcssScene scene(backend, pcssSettings(false));
            REQUIRE(scene.gpu.device);
            scene.edgeCaster(4.0f);
            scene.light(spotDown(), {.maxResolution = 128, .spotNear = 0.5f, .spotRange = 20.0f});
            scene.frame();
            const auto before = scene.image();
            CHECK(scene.shadows->gpuData().soft == glm::vec4(0.0f));
            // Taille de source et réglages du PCSS sans effet tant qu'il est éteint.
            scene.shadows->setLightParams(0, {.maxResolution = 128, .spotNear = 0.5f, .spotRange = 20.0f, .sourceRadius = 1.0f});
            rd::ShadowSettings tuned = pcssSettings(false);
            tuned.softMaxRadius = 32.0f;
            tuned.softSamples = 64;
            REQUIRE(scene.shadows->setSettings(tuned).has_value());
            scene.frame();
            CHECK(scene.image() == before);
            CHECK(scene.shadows->gpuData().spotSource[0] == glm::vec4(0.0f));
            // Allumé : autre image ; éteint de nouveau : la même qu'avant.
            tuned.softShadows = true;
            REQUIRE(scene.shadows->setSettings(tuned).has_value());
            scene.frame();
            CHECK(scene.image() != before);
            tuned.softShadows = false;
            REQUIRE(scene.shadows->setSettings(tuned).has_value());
            scene.frame();
            CHECK(scene.image() == before);
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("PCSS GPU cost: time of the scene pass at 1280x720 (sun, spot, point light), PCF against PCSS, measured with the GPU timers")
    {
        FOR_EACH_BACKEND(backend)
        {
            rd::ShadowSettings settings;
            settings.cascadeUpdateInterval = {1, 1, 1, 1};
            PcssScene scene(backend, settings);
            REQUIRE(scene.gpu.device);
            if (!scene.gpu.device->capabilities().timestampQueries)
            {
                MESSAGE("no timestamp queries: cost not measured");
                continue;
            }
            constexpr std::uint32_t kWidth = 1280;
            constexpr std::uint32_t kHeight = 720;
            scene.renderer->setOutputResolution(kWidth, kHeight);
            scene.camera.setPerspective();
            scene.camera.setFovDegrees(60.0f);
            scene.camera.setAspect(kWidth, kHeight);
            scene.camera.setPosition({0.0f, 6.0f, 10.0f});
            scene.camera.setOrientation(glm::normalize(glm::vec3(0.0f, -6.0f, -10.0f)));
            scene.camera.setUp({0.0f, 1.0f, 0.0f});
            // Le vrai matériau récepteur (mesh.frag avec OROSMO_SHADOWS), trois lumières ombrées.
            auto g = rd::Mesh::create(*scene.gpu.device, quadData(-20, -20, 20, 20, 0.0f, "ground"));
            REQUIRE(g.has_value());
            rd::Mesh ground = std::move(*g);
            ground.setProgram(scene.shadows->receiverProgram());
            ground.setMaterialGroup(scene.shadows->receiverGroup());
            rd::MeshBuilder builder(rd::MeshLayout::kColored);
            for (int i = 0; i < 9; ++i)
            {
                builder.addSphere(glm::vec3(0.6f), glm::vec4(1.0f),
                                  glm::vec3(static_cast<float>(i % 3 - 1) * 3.0f, 1.5f, static_cast<float>(i / 3 - 1) * 3.0f));
            }
            auto spheres = builder.create(*scene.gpu.device);
            REQUIRE(spheres.has_value());
            REQUIRE(scene.shadows->addMeshCaster(*spheres, rd::Aabb::empty(), rd::CasterMobility::kStatic).has_value());
            const auto shadowed = [](rd::Light l)
            {
                l.shadowMode = rd::ShadowMode::kDynamic;
                return l;
            };
            scene.lights.addLight(shadowed(rd::directionalLight({0.3f, 1.0f, 0.2f}, {1, 1, 1}, 1.0f)));
            scene.lights.addLight(shadowed(rd::spotLight({2, 6, 2}, glm::normalize(glm::vec3(-0.3f, -1, -0.3f)), {1, 1, 1}, 1.0f,
                                                         std::cos(glm::radians(45.0f)), 0.9f, 0.0f, 0.0f)));
            scene.lights.addLight(shadowed(rd::pointLight({.position = {-2, 4, 1}, .range = 20.0f})));
            scene.lights.setAmbientLight({1, 1, 1}, 0.1f);
            REQUIRE(scene.lights.upload().has_value());
            scene.shadows->setLightParams(1, {.sourceRadius = 0.25f});
            scene.shadows->setLightParams(2, {.spotRange = 20.0f, .sourceRadius = 0.25f});
            rd::ProfilerGpuTimerFactory timers(*scene.gpu.device);
            orosmo::core::Profiler::SetGpuTimerFactory(&timers);
            const std::string prefix = scene.renderer->renderGraph().profilePrefix();
            const TextureHandle out = scene.gpu.target(Format::kRGBA8Unorm, {kWidth, kHeight}, "pcss.cost");
            struct Variant
            {
                const char *name;
                bool soft;
                std::uint32_t samples;
                std::uint32_t search;
            };
            for (const Variant v : {Variant{"PCF 3x3", false, 16, 8}, Variant{"PCSS low (8 + 5 x 5)", true, 8, 4},
                                    Variant{"PCSS high (16 + 9 x 5)", true, 16, 8}, Variant{"PCF 3x3 again", false, 16, 8},
                                    Variant{"PCSS high again", true, 16, 8}})
            {
                rd::ShadowSettings s = scene.shadows->settings();
                s.softShadows = v.soft;
                s.softSamples = v.samples;
                s.softSearchSamples = v.search;
                REQUIRE(scene.shadows->setSettings(s).has_value());
                std::vector<double> times;
                const int frames = tests::measuredFrames(24, 8); // 4 images de mise en route, puis les mesures
                for (int i = 0; i < frames; ++i)
                {
                    scene.gpu.run(
                        [&](CommandEncoder &e)
                        {
                            timers.setEncoder(&e);
                            REQUIRE(scene.renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                            REQUIRE(scene.renderer->setCamera(scene.camera).has_value());
                            REQUIRE(scene.renderer->drawMesh(ground, scene.camera).has_value());
                            REQUIRE(scene.renderer->endFrame({out, Format::kRGBA8Unorm, {kWidth, kHeight}}).has_value());
                            timers.setEncoder(nullptr);
                        });
                    REQUIRE(scene.gpu.device->present().has_value()); // termine l'image : sous Vulkan, les horodatages deviennent lisibles
                    scene.gpu.device->waitIdle();
                    orosmo::core::Profiler::Process();
                    if (i >= 4)
                    {
                        const auto t = orosmo::core::Profiler::GetLastTime(prefix + "scene");
                        if (t.count() > 0)
                        {
                            times.push_back(std::chrono::duration<double, std::milli>(t).count());
                        }
                    }
                }
                REQUIRE_FALSE(times.empty());
                std::sort(times.begin(), times.end());
                MESSAGE(std::string(tests::backendName(backend)), " 1280x720, ", std::string(v.name), ": scene pass median ",
                        times[times.size() / 2], " ms, min ", times.front(), " ms (", times.size(), " frames)");
            }
            orosmo::core::Profiler::ClearGpuQueries();
            orosmo::core::Profiler::SetGpuTimerFactory(nullptr);
            CHECK(scene.gpu.device->validationErrorCount() == 0);
        }
    }
}
