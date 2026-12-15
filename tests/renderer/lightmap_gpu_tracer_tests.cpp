// M10 bis L14 (REN-16, EXT-03, G1012, G1029) : traceur GPU des lightmaps (`GpuLightmapTracer`, lightmap_gpu_tracer.hpp).
//   - suite « lightmap/tracer » (sans GPU) : choix du traceur (`chooseLightmapper`, `makeLightmapTracer`) selon le réglage et des
//     `Capabilities` simulées, CPU par défaut, repli sans périphérique ;
//   - suite « renderer/lightmap/gpu-tracer » (GPU, OpenGL et Vulkan ; ray queries matérielles en plus quand elles existent) :
//     GPU contre CPU sur les scènes de référence (direct de chaque type de lumière et ciel, four blanc à 1 et plusieurs rebonds,
//     panneau émissif, boîte de Cornell, albédo texturé, texels invalides), écart mesuré et borné ; mêmes octets à deux cuissons
//     et quel que soit le découpage en lots ; repli sur le CPU sans compute ; erreurs ; temps CPU contre GPU (indicatif).
// Validation Vulkan et GL_KHR_debug : 0 erreur.
#include <doctest/doctest.h>

#include "renderer/counting_device.hpp"
#include "renderer/lightmap_scenes.hpp"
#include "renderer/repo_paths.hpp"
#include "rhi/gpu_fixture.hpp"

#include <orosmo/core/log.hpp>
#include <orosmo/core/tasks.hpp>
#include <orosmo/renderer/lightmap_gpu_tracer.hpp>
#include <orosmo/renderer/render_context.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace rd = orosmo::renderer;
namespace core = orosmo::core;

using namespace tests::lightmap_scenes;

namespace
{

fs::path shaderDir() { return tests::repoRoot(__FILE__) / "shaders" / "rhi"; }

// Toutes les sorties d'une cuisson.
struct Outputs
{
    std::vector<glm::vec3> radiance;
    std::vector<std::uint8_t> validity;
    std::vector<glm::vec3> indirect;
    std::vector<float> variance;
};

Outputs bakeAll(rd::LightmapTracer &tracer, const rd::LightmapScene &scene, const std::vector<rd::LightmapSurfacePoint> &points,
                const rd::LightmapSettings &settings)
{
    Outputs out{std::vector<glm::vec3>(points.size(), glm::vec3(-1.0f)), std::vector<std::uint8_t>(points.size(), 7),
                std::vector<glm::vec3>(points.size(), glm::vec3(-1.0f)), std::vector<float>(points.size(), -1.0f)};
    auto baked =
        tracer.bake(scene, points, settings,
                    rd::LightmapBakeTargets{
                        .radiance = out.radiance, .validity = out.validity, .indirect = out.indirect, .indirectVariance = out.variance});
    INFO("bake: ", baked ? "" : baked.error().message);
    REQUIRE(baked.has_value());
    return out;
}

Outputs bakeCpu(const rd::LightmapScene &scene, const std::vector<rd::LightmapSurfacePoint> &points, const rd::LightmapSettings &settings)
{
    core::TaskSystem tasks;
    rd::CpuLightmapTracer tracer(&tasks);
    return bakeAll(tracer, scene, points, settings);
}

rd::LightmapSettings paths(std::uint32_t count, std::uint32_t bounces)
{
    rd::LightmapSettings s;
    s.directSamples = 16;
    s.environmentSamples = 16;
    s.indirectSamples = count;
    s.bounces = bounces;
    return s;
}

double luminance(const glm::vec3 &v) { return 0.2126 * v.x + 0.7152 * v.y + 0.0722 * v.z; }

// Écart GPU contre CPU : par point, |g - c| / max(|c|, plancher) sur le pire canal (plancher = 1 % de la luminance moyenne du CPU,
// pour les points presque noirs) ; part des points sous `tolerance`, écart moyen et maximal, et écart des moyennes (biais).
struct Gap
{
    std::size_t points = 0;
    std::size_t within = 0;
    double mean = 0.0;
    double max = 0.0;
    double bias = 0.0; // |moyenne GPU - moyenne CPU| / moyenne CPU (luminance)
    double fraction() const { return points == 0 ? 1.0 : static_cast<double>(within) / static_cast<double>(points); }
};

Gap gapOf(const std::vector<glm::vec3> &cpu, const std::vector<glm::vec3> &gpu, double tolerance)
{
    Gap gap;
    double cpuSum = 0.0;
    double gpuSum = 0.0;
    for (std::size_t i = 0; i < cpu.size(); ++i)
    {
        cpuSum += luminance(cpu[i]);
        gpuSum += luminance(gpu[i]);
    }
    const double floor = std::max(1e-6, 0.01 * cpuSum / static_cast<double>(std::max<std::size_t>(cpu.size(), 1)));
    for (std::size_t i = 0; i < cpu.size(); ++i)
    {
        double worst = 0.0;
        for (int c = 0; c < 3; ++c)
        {
            const double reference = cpu[i][c];
            const double value = gpu[i][c];
            // Un canal non fini compte comme un écart infini (std::max garderait 0 devant un NaN ; revue de la PR #152).
            const double gap = std::abs(value - reference) / std::max(std::abs(reference), floor);
            worst = std::isfinite(reference) && std::isfinite(value) && std::isfinite(gap) ? std::max(worst, gap)
                                                                                           : std::numeric_limits<double>::infinity();
        }
        ++gap.points;
        gap.within += worst <= tolerance ? 1u : 0u;
        gap.mean += worst;
        gap.max = std::max(gap.max, worst);
    }
    gap.mean /= static_cast<double>(std::max<std::size_t>(gap.points, 1));
    gap.bias = cpuSum > 0.0 ? std::abs(gpuSum - cpuSum) / cpuSum : std::abs(gpuSum);
    return gap;
}

void report(const std::string &what, const Gap &gap, double tolerance)
{
    MESSAGE(what, ": ", gap.within, " / ", gap.points, " points within ", tolerance * 100.0, " %, mean gap ", gap.mean * 100.0, " %, max ",
            gap.max * 100.0, " %, bias of the mean ", gap.bias * 100.0, " %");
}

template <typename T> bool sameBytes(const std::vector<T> &a, const std::vector<T> &b)
{
    return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(T)) == 0);
}

bool sameBytes(const Outputs &a, const Outputs &b)
{
    return sameBytes(a.radiance, b.radiance) && sameBytes(a.validity, b.validity) && sameBytes(a.indirect, b.indirect) &&
           sameBytes(a.variance, b.variance);
}

// Points de la scène de la somme de contrôle (sol et points libres) et de la boîte de Cornell (sol, fond, murs).
std::vector<rd::LightmapSurfacePoint> cornellPoints(int n)
{
    std::vector<rd::LightmapSurfacePoint> points;
    for (const Face face : {kBottom, kTop, kLeft, kRight, kBack})
    {
        const std::vector<rd::LightmapSurfacePoint> grid = cornellFace(face, n);
        points.insert(points.end(), grid.begin(), grid.end());
    }
    return points;
}

// Règle 11 (revue de la PR #152) : le traceur GPU n'est attendu que si `Capabilities` le permet (compute, 7 storage buffers) ;
// sinon le repli sur le CPU est vérifié, et les comparaisons GPU du périphérique sont sautées.
bool lightmapperOn(Device &device)
{
    const Capabilities &caps = device.capabilities();
    if (rd::gpuLightmapperSupported(caps))
        return true;
    CHECK(rd::chooseLightmapper(rd::Lightmapper::kGpu, &caps) == rd::Lightmapper::kCpu);
    const std::string said = "GPU lightmapper not supported by " + caps.deviceName + ": CPU fallback checked, GPU comparisons skipped";
    MESSAGE(said);
    return false;
}

// Contexte de rendu d'un périphérique (bibliothèque de shaders du dépôt).
std::unique_ptr<rd::RenderContext> contextOf(Device &device) { return rd::RenderContext::create(device, shaderDir()); }

std::unique_ptr<rd::GpuLightmapTracer> gpuTracer(rd::RenderContext &context, const rd::GpuLightmapTracerDesc &desc = {})
{
    auto created = rd::GpuLightmapTracer::create(context, desc);
    INFO("GpuLightmapTracer: ", created ? "" : created.error().message);
    REQUIRE(created.has_value());
    return std::move(*created);
}

// Périphérique Vulkan avec ray queries matérielles ; nul sans elles, ou sur lavapipe en 128 bits (G1095).
std::unique_ptr<Device> rayQueryDevice()
{
    if (!isBackendCompiled(Backend::kVulkan))
        return nullptr;
    DeviceDesc desc;
    desc.backend = Backend::kVulkan;
    desc.surface.size = {32, 32};
    desc.enableRayQuery = true;
    auto created = createDevice(desc);
    if (!created || !(*created)->capabilities().rayQuery)
        return nullptr;
    const std::string &name = (*created)->capabilities().deviceName;
    if (name.starts_with("llvmpipe") && name.find(", 128 bits)") != std::string::npos)
        return nullptr;
    return std::move(*created);
}

// Tolérance GPU / CPU. Le GPU suit les mêmes chemins que le CPU (mêmes nombres aléatoires, mêmes strates, mêmes constantes
// précalculées sur le CPU) : l'écart ne vient que des derniers bits (division et racine du GPU à 2,5 ulp au plus, ordre des
// opérations). Mesuré (Intel Arc, Mesa 26.1.6 ; llvmpipe et lavapipe de Mesa 25.2.8 ; OpenGL, Vulkan logiciel et matériel) :
// écart relatif par point de 8,5e-7 au plus, biais de la moyenne de 7,6e-8 au plus. Seuils : 1e-4 par point (cent fois la mesure),
// pour 99 % des points au moins (un arrondi qui fait basculer une roulette russe ou une strate sur un autre GPU change tout le
// chemin d'un point : il reste sans biais mais diffère de plus de 1e-4) ; biais de la moyenne 1e-4.
constexpr double kSamePath = 1e-4;
constexpr double kSamePathFraction = 0.99;
constexpr double kSamePathBias = 1e-4;

// GPU contre CPU sur les scènes de référence, sur un périphérique. `label` : backend et voie du tracé.
void compareReferenceScenes(Gpu &gpu, const std::string &label)
{
    auto context = contextOf(*gpu);
    auto tracer = gpuTracer(*context);
    CAPTURE(label);

    // 1. Direct de chaque type de lumière (ponctuelle à source sphérique, projecteur à ombre nette, soleil à diamètre apparent,
    //    rectangle, disque double face) et ciel (ambiante et environnement en SH) occultés par 12 boîtes ; sol et points libres.
    {
        const rd::LightmapScene scene = checksumScene();
        const std::vector<rd::LightmapSurfacePoint> points = checksumPoints();
        rd::LightmapSettings settings = paths(16, 0);
        settings.directSamples = 32;
        settings.environmentSamples = 32;
        const Outputs cpu = bakeCpu(scene, points, settings);
        const Outputs gpuOut = bakeAll(*tracer, scene, points, settings);
        const Gap gap = gapOf(cpu.radiance, gpuOut.radiance, kSamePath);
        report(label + " direct (5 lights, sky, 12 boxes)", gap, kSamePath);
        CHECK(tracer->stats().dispatches >= 1u);
        CHECK(gap.fraction() >= kSamePathFraction);
        CHECK(gap.bias <= kSamePathBias);
        CHECK(sameBytes(cpu.validity, gpuOut.validity));
    }

    // 2. Four blanc : un rebond, chaque chemin vaut exactement Le (1 + ρ) ; plusieurs rebonds (roulette dès le 2e) : même
    //    moyenne que le CPU et que la série.
    {
        const glm::vec3 emission(1.0f, 0.5f, 2.0f);
        const glm::vec3 rho(0.9f, 0.5f, 0.2f);
        const rd::LightmapScene scene = whiteFurnace(rho, emission);
        const std::vector<rd::LightmapSurfacePoint> points = furnacePoints();
        const Outputs one = bakeAll(*tracer, scene, points, paths(64, 1));
        for (std::size_t i = 0; i < points.size(); ++i)
        {
            CAPTURE(i);
            for (int c = 0; c < 3; ++c)
                CHECK(one.radiance[i][c] == doctest::Approx(emission[c] * (1.0f + rho[c])).epsilon(1e-4));
            CHECK(one.validity[i] == 1);
        }
        const Outputs cpu = bakeCpu(scene, points, paths(256, 4));
        const Outputs many = bakeAll(*tracer, scene, points, paths(256, 4));
        glm::vec3 series(0.0f);
        glm::vec3 power(1.0f);
        for (int k = 0; k <= 4; ++k)
        {
            series += emission * power;
            power *= rho;
        }
        const glm::vec3 cpuMean = mean(cpu.radiance);
        const glm::vec3 gpuMean = mean(many.radiance);
        const Gap gap = gapOf(cpu.radiance, many.radiance, kSamePath);
        report(label + " white furnace, 4 bounces", gap, kSamePath);
        MESSAGE(label, " white furnace 4 bounces: CPU mean ", cpuMean.x, " ", cpuMean.y, " ", cpuMean.z, ", GPU mean ", gpuMean.x, " ",
                gpuMean.y, " ", gpuMean.z, ", series ", series.x, " ", series.y, " ", series.z);
        for (int c = 0; c < 3; ++c)
        {
            CHECK(gpuMean[c] == doctest::Approx(cpuMean[c]).epsilon(kSamePathBias));
            CHECK(gpuMean[c] == doctest::Approx(series[c]).epsilon(0.02));
        }
        CHECK(gap.fraction() >= kSamePathFraction);
    }

    // 3. Panneau émissif (setGlow) : vu par un rebond, il éclaire comme la lumière rectangulaire de même radiance.
    {
        const glm::vec3 emission(2.0f, 1.0f, 0.5f);
        rd::LightmapScene glowing;
        glowing.materials = {{.baseColor = glm::vec3(0.0f)}, {.baseColor = glm::vec3(0.0f), .emission = emission}};
        addFacingQuad(glowing, {-0.5f, 1.0f, -0.5f}, {1, 0, 0}, {0, 0, 1}, 1);
        const std::vector<rd::LightmapSurfacePoint> points = {{{0.0f, 0.0f, 0.0f}, {0, 1, 0}},
                                                              {{0.7f, 0.0f, 0.2f}, {0, 1, 0}},
                                                              {{-1.5f, 0.0f, 0.0f}, {0, 1, 0}},
                                                              {{0.0f, 0.5f, 0.0f}, {1, 0, 0}}};
        const Outputs cpu = bakeCpu(glowing, points, paths(4096, 1));
        const Outputs gpuOut = bakeAll(*tracer, glowing, points, paths(4096, 1));
        const Gap gap = gapOf(cpu.radiance, gpuOut.radiance, kSamePath);
        report(label + " emissive panel", gap, kSamePath);
        CHECK(gap.max <= kSamePath);
    }

    // 4. Boîte de Cornell : sol, plafond, murs et fond (5 × 8 × 8 points), un et trois rebonds ; masque de validité et variance.
    {
        const rd::LightmapScene scene = cornellBox();
        const std::vector<rd::LightmapSurfacePoint> points = cornellPoints(8);
        for (const std::uint32_t bounces : {1u, 3u})
        {
            CAPTURE(bounces);
            const rd::LightmapSettings settings = paths(128, bounces);
            const Outputs cpu = bakeCpu(scene, points, settings);
            const Outputs gpuOut = bakeAll(*tracer, scene, points, settings);
            const Gap gap = gapOf(cpu.radiance, gpuOut.radiance, kSamePath);
            const Gap indirectGap = gapOf(cpu.indirect, gpuOut.indirect, kSamePath);
            report(label + " Cornell box, " + std::to_string(bounces) + " bounce(s), total", gap, kSamePath);
            report(label + " Cornell box, " + std::to_string(bounces) + " bounce(s), indirect", indirectGap, kSamePath);
            CHECK(gap.fraction() >= kSamePathFraction);
            CHECK(indirectGap.fraction() >= kSamePathFraction);
            CHECK(gap.bias <= kSamePathBias);
            CHECK(indirectGap.bias <= kSamePathBias);
            CHECK(sameBytes(cpu.validity, gpuOut.validity));
            double cpuVariance = 0.0;
            double gpuVariance = 0.0;
            for (std::size_t i = 0; i < points.size(); ++i)
            {
                cpuVariance += cpu.variance[i];
                gpuVariance += gpuOut.variance[i];
                CHECK(gpuOut.variance[i] >= 0.0f);
            }
            MESSAGE(label, " Cornell box ", bounces, " bounce(s): variance sum CPU ", cpuVariance, ", GPU ", gpuVariance);
            CHECK(gpuVariance == doctest::Approx(cpuVariance).epsilon(1e-3));
        }
    }

    // 5. Albédo texturé (four blanc d'une texture uniforme et texture 2 × 2 en damier sur le sol d'une boîte).
    {
        rd::LightmapScene textured = whiteFurnace(glm::vec3(1.0f), glm::vec3(1.0f));
        textured.textures.push_back({.width = 1, .height = 1, .texels = {glm::vec3(0.6f, 0.4f, 0.2f)}});
        textured.materials[0].baseColorTexture = 0;
        const std::vector<rd::LightmapSurfacePoint> points = furnacePoints();
        const Outputs a = bakeAll(*tracer, textured, points, paths(32, 1));
        for (std::size_t i = 0; i < points.size(); ++i)
            for (int c = 0; c < 3; ++c)
                CHECK(a.radiance[i][c] == doctest::Approx(1.0f + glm::vec3(0.6f, 0.4f, 0.2f)[c]).epsilon(1e-4));

        rd::LightmapScene board = cornellBox();
        board.textures.push_back({.width = 2, .height = 2, .texels = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {1, 1, 1}}});
        board.textures.push_back({.width = 4, .height = 4, .texels = {}}); // incomplète : blanche
        board.materials.push_back({.baseColor = glm::vec3(0.8f), .baseColorTexture = 0});
        board.materials.push_back({.baseColor = glm::vec3(0.8f), .baseColorTexture = 1});
        for (std::size_t t = 0; t < board.triangles.size(); ++t)
        {
            rd::LightmapTriangle &triangle = board.triangles[t];
            if (triangle.positions[0].y == 0.0f && triangle.positions[1].y == 0.0f && triangle.positions[2].y == 0.0f)
            {
                triangle.material = 3; // sol en damier
                for (int k = 0; k < 3; ++k)
                    triangle.uvs[k] = glm::vec2(triangle.positions[k].x * 3.0f, triangle.positions[k].z * 3.0f);
            }
            else if (triangle.positions[0].z == 0.0f && triangle.positions[1].z == 0.0f && triangle.positions[2].z == 0.0f)
                triangle.material = 4; // fond : texture incomplète
        }
        const std::vector<rd::LightmapSurfacePoint> wall = cornellFace(kBack, 8);
        const Outputs cpu = bakeCpu(board, wall, paths(128, 2));
        const Outputs gpuOut = bakeAll(*tracer, board, wall, paths(128, 2));
        const Gap gap = gapOf(cpu.radiance, gpuOut.radiance, kSamePath);
        report(label + " textured floor", gap, kSamePath);
        CHECK(gap.fraction() >= kSamePathFraction);
        CHECK(gap.bias <= kSamePathBias);
    }

    // 6. Texels invalides (« Backface Tolerance ») : mêmes masques que le CPU, normale nulle comprise.
    {
        rd::LightmapScene scene;
        scene.materials = {{.baseColor = glm::vec3(0.7f), .doubleSided = true}, {.baseColor = glm::vec3(0.5f)}};
        addFloor(scene, 10.0f);
        addOrientedBox(scene, {-0.5f, 0.0f, -0.5f}, {0.5f, 1.0f, 0.5f}, false, {1, 1, 1, 1, 1, 1});
        scene.lights.push_back({.light = rd::directionalLight({.direction = {0.3f, -1, 0.2f}, .intensity = 2.0f})});
        scene.sky.ambient = glm::vec3(0.2f);
        const std::vector<rd::LightmapSurfacePoint> points = {{{0.0f, 0.0f, 0.0f}, {0, 1, 0}}, {{0.1f, 0.5f, 0.0f}, {1, 0, 0}},
                                                              {{2.0f, 0.0f, 0.0f}, {0, 1, 0}}, {{0.6f, 0.0f, 0.0f}, {0, 1, 0}},
                                                              {{0.0f, 1.0f, 0.0f}, {0, 1, 0}}, {{3.0f, 0.0f, 0.0f}, {0, 0, 0}}};
        const std::vector<std::uint8_t> expected = {0, 0, 1, 1, 1, 0};
        for (const std::uint32_t bounces : {0u, 2u})
        {
            CAPTURE(bounces);
            const Outputs gpuOut = bakeAll(*tracer, scene, points, paths(64, bounces));
            CHECK(gpuOut.validity == expected);
            CHECK(gpuOut.radiance[5] == glm::vec3(0.0f));
            if (bounces == 0)
            {
                for (std::size_t i = 0; i < points.size(); ++i)
                {
                    CHECK(gpuOut.indirect[i] == glm::vec3(0.0f));
                    CHECK(gpuOut.variance[i] == 0.0f);
                }
            }
        }
    }

    // 7. Points sur une arête (bas d'un mur posé sur le sol, sol au pied du mur), comme les texels du G-buffer : les rayons
    //    partent à hauteur du sol, qu'ils touchent à t = 0. Le CPU ne compte que 0 < t < tMax ; le GPU doit faire de même
    //    (sans cela : texels du bas du mur invalides et deux fois plus sombres, trouvé sur la pièce de lightmap_render_tests).
    {
        rd::LightmapScene scene;
        scene.materials = {{.baseColor = glm::vec3(0.8f, 0.7f, 0.6f)}, {.baseColor = glm::vec3(0.4f, 0.5f, 0.6f)}};
        addFacingQuad(scene, {-2.0f, 0.0f, -2.0f}, {0, 0, 4}, {4, 0, 0}, 0); // sol, face vers +y
        addOrientedBox(scene, {-2.2f, 0.0f, -2.0f}, {-2.0f, 2.0f, 2.0f}, false, {1, 1, 1, 1, 1, 1});
        scene.lights.push_back(
            {.light = rd::pointLight({.position = {-0.5f, 1.5f, 0.0f}, .intensity = 2.0f, .range = 25.0f}), .sourceRadius = 0.0f});
        scene.sky.ambient = glm::vec3(0.05f);
        std::vector<rd::LightmapSurfacePoint> points;
        for (int i = 0; i < 16; ++i)
        {
            const float z = -1.9f + 0.25f * static_cast<float>(i);
            points.push_back({{-2.0f, 0.0f, z}, {1, 0, 0}}); // bas du mur
            points.push_back({{-2.0f, 0.0f, z}, {0, 1, 0}}); // pied du mur, sur le sol
            points.push_back({{-2.0f, 0.05f * static_cast<float>(i), z}, {1, 0, 0}});
        }
        const rd::LightmapSettings settings = paths(64, 2);
        const Outputs cpu = bakeCpu(scene, points, settings);
        const Outputs gpuOut = bakeAll(*tracer, scene, points, settings);
        const Gap gap = gapOf(cpu.radiance, gpuOut.radiance, kSamePath);
        report(label + " points on the edge of a wall standing on the floor", gap, kSamePath);
        CHECK(sameBytes(cpu.validity, gpuOut.validity));
        CHECK(gap.fraction() >= kSamePathFraction);
        CHECK(gap.bias <= kSamePathBias);
    }
    // Borne de la boucle du shader (revue de la PR #152) : jamais atteinte sur les scènes de référence.
    CHECK(tracer->stats().stepLimitPoints == 0u);
    gpu->waitIdle();
    gpu.expectNoValidationErrors();
}

} // namespace

TEST_SUITE("lightmap/tracer")
{
    TEST_CASE("M10bis-L14 lightmapper choice: CPU by default; GPU or auto need compute and 7 storage buffers; CPU fallback with a reason")
    {
        // CPU par défaut, préréglages compris : la cuisson reste identique à l'octet (règle 9).
        CHECK(rd::LightmapSettings{}.lightmapper == rd::Lightmapper::kCpu);
        for (const rd::LightmapQuality quality : {rd::LightmapQuality::kPreview, rd::LightmapQuality::kMedium, rd::LightmapQuality::kHigh})
            CHECK(rd::LightmapSettings::fromQuality(quality).lightmapper == rd::Lightmapper::kCpu);
        CHECK(std::string(rd::lightmapperName(rd::Lightmapper::kCpu)) == "cpu");
        CHECK(std::string(rd::lightmapperName(rd::Lightmapper::kGpu)) == "gpu");
        CHECK(std::string(rd::lightmapperName(rd::Lightmapper::kAuto)) == "auto");
        rd::LightmapSettings bad;
        bad.lightmapper = static_cast<rd::Lightmapper>(7);
        CHECK((bad.validate().error().code == core::ErrorCode::kInvalidArgument));

        // Capacités simulées.
        Capabilities full;
        full.compute = true;
        full.maxStorageBufferBindings = 8;
        Capabilities noCompute = full;
        noCompute.compute = false;
        Capabilities few = full;
        few.maxStorageBufferBindings = rd::kLightmapGpuBindings - 1;
        CHECK(rd::kLightmapGpuBindings == 7u);
        CHECK(rd::gpuLightmapperSupported(full));
        CHECK_FALSE(rd::gpuLightmapperSupported(noCompute));
        CHECK_FALSE(rd::gpuLightmapperSupported(few));
        for (const rd::Lightmapper wanted : {rd::Lightmapper::kGpu, rd::Lightmapper::kAuto})
        {
            CHECK(rd::chooseLightmapper(wanted, &full) == rd::Lightmapper::kGpu);
            CHECK(rd::chooseLightmapper(wanted, &noCompute) == rd::Lightmapper::kCpu);
            CHECK(rd::chooseLightmapper(wanted, &few) == rd::Lightmapper::kCpu);
            CHECK(rd::chooseLightmapper(wanted, nullptr) == rd::Lightmapper::kCpu);
        }
        CHECK(rd::chooseLightmapper(rd::Lightmapper::kCpu, &full) == rd::Lightmapper::kCpu);

        // Sans périphérique : le CPU, avec la raison ; kCpu n'en donne pas.
        for (const rd::Lightmapper wanted : {rd::Lightmapper::kCpu, rd::Lightmapper::kGpu, rd::Lightmapper::kAuto})
        {
            rd::LightmapSettings settings;
            settings.lightmapper = wanted;
            const rd::LightmapTracerChoice choice = rd::makeLightmapTracer(settings, nullptr, nullptr);
            REQUIRE(choice.tracer != nullptr);
            CHECK(choice.used == rd::Lightmapper::kCpu);
            CHECK(dynamic_cast<rd::CpuLightmapTracer *>(choice.tracer.get()) != nullptr);
            CHECK(choice.reason.empty() == (wanted == rd::Lightmapper::kCpu));
        }
    }
}

TEST_SUITE("lightmap/tracer")
{
    TEST_CASE("M10bis-L14 GPU lightmapper step bound: exact count of the shader loop turns, by phase")
    {
        rd::LightmapSettings settings;
        settings.directSamples = 16;
        settings.environmentSamples = 8;
        settings.indirectSamples = 32;
        settings.bounces = 3;
        // Direct 5 × (16 + 2) + 1 = 91 ; ciel 8 + 2 = 10 ; chemins 32 × (1 + 4 + 3 × (3 × 5 + 2)) + 1 = 32 × 56 + 1 = 1793.
        CHECK(rd::lightmapGpuStepBound(5, settings, true) == 91u + 10u + 1793u);
        CHECK(rd::lightmapGpuStepBound(5, settings, false) == 91u + 10u);
        // Sans lumière ni rebond : un tour de fin des lumières, le ciel, et deux tours par chemin (ouverture, segment).
        settings.bounces = 0;
        CHECK(rd::lightmapGpuStepBound(0, settings, true) == 1u + 10u + 32u * 2u + 1u);
        // Réglages maximaux de validate (65 536 échantillons, 16 rebonds) : la borne et sa marge tiennent sur 32 bits pour 64
        // lumières (au-delà, le traceur pousse 2^32 - 1).
        settings.directSamples = 65536;
        settings.environmentSamples = 65536;
        settings.indirectSamples = 65536;
        settings.bounces = 16;
        CHECK(rd::lightmapGpuStepBound(64, settings, true) + rd::kLightmapGpuStepMargin < std::numeric_limits<std::uint32_t>::max());
    }
}

TEST_SUITE("renderer/lightmap/gpu-tracer")
{
    TEST_CASE("M10bis-L14 GPU lightmapper step bound: exact bound, default and no bound give the same bytes; a short bound stops "
              "points, marks them invalid and the CPU counts them")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            SKIP_TEST_IF_NULL(gpu.device.get(), "GPU device");
            if (!lightmapperOn(*gpu))
                continue;
            auto context = contextOf(*gpu);
            struct Case
            {
                const char *name;
                rd::LightmapScene scene;
                std::vector<rd::LightmapSurfacePoint> points;
                rd::LightmapSettings settings;
            };
            rd::LightmapSettings direct = paths(16, 0);
            direct.directSamples = 32;
            direct.environmentSamples = 32;
            std::vector<Case> cases;
            cases.push_back({"5 lights and sky, direct", checksumScene(), checksumPoints(), direct});
            cases.push_back({"5 lights and sky, 3 bounces (NEE at each hit)", checksumScene(), checksumPoints(), paths(8, 3)});
            cases.push_back({"Cornell box, 3 bounces", cornellBox(), cornellPoints(8), paths(64, 3)});
            for (const Case &c : cases)
            {
                CAPTURE(std::string(c.name));
                const std::uint64_t bound = rd::lightmapGpuStepBound(c.scene.lights.size(), c.settings, true);
                REQUIRE(bound < std::numeric_limits<std::uint32_t>::max());
                auto byDefault = gpuTracer(*context);
                auto exact = gpuTracer(*context, {.maxSteps = static_cast<std::uint32_t>(bound)});
                auto unbounded = gpuTracer(*context, {.maxSteps = std::numeric_limits<std::uint32_t>::max()});
                const Outputs a = bakeAll(*byDefault, c.scene, c.points, c.settings);
                const Outputs b = bakeAll(*exact, c.scene, c.points, c.settings);
                const Outputs u = bakeAll(*unbounded, c.scene, c.points, c.settings);
                CHECK(byDefault->stats().maxSteps == bound + rd::kLightmapGpuStepMargin);
                CHECK(sameBytes(a, b));
                CHECK(sameBytes(a, u));
                CHECK(byDefault->stats().stepLimitPoints == 0u);
                CHECK(exact->stats().stepLimitPoints == 0u);
                CHECK(unbounded->stats().stepLimitPoints == 0u);
                MESSAGE(std::string(c.name), ": bound ", bound, " steps per point (pushed ", byDefault->stats().maxSteps, "), same bytes");
            }

            // Borne trop courte (4 tours) : chaque point s'arrête, sort à 0 et invalide ; le CPU les compte et le dit.
            const Case &c = cases[2];
            auto shortBound = gpuTracer(*context, {.maxSteps = 4});
            // Le journal regroupe les messages identiques (`repetition`) : compter les répétitions, pas les messages nouveaux.
            const auto timesWarned = []
            {
                std::size_t times = 0;
                for (const core::Logger::Record &record : core::Logger::RecordsSince(0))
                    times += record.message.find("reached the shader step bound") != std::string::npos ? record.repetition : 0;
                return times;
            };
            const std::size_t warnedBefore = timesWarned();
            const Outputs s = bakeAll(*shortBound, c.scene, c.points, c.settings);
            CHECK(shortBound->stats().stepLimitPoints == c.points.size());
            for (std::size_t i = 0; i < c.points.size(); ++i)
            {
                CAPTURE(i);
                CHECK(s.validity[i] == 0);
                CHECK((s.radiance[i] == glm::vec3(0.0f)));
                CHECK((s.indirect[i] == glm::vec3(0.0f)));
                CHECK(s.variance[i] == 0.0f);
            }
            CHECK(timesWarned() == warnedBefore + 1u);
            gpu->waitIdle();
            gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("M10bis-L14 GPU lightmapper vs CPU on reference scenes (software BVH, OpenGL and Vulkan): direct, white furnace, emissive "
              "panel, Cornell box, textures, validity, points on an edge")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            SKIP_TEST_IF_NULL(gpu.device.get(), "GPU device");
            if (!lightmapperOn(*gpu))
                continue;
            compareReferenceScenes(gpu, std::string(tests::backendName(backend)) + " software");
        }
    }

    TEST_CASE("M10bis-L14 GPU lightmapper vs CPU through hardware ray queries (Vulkan, when the driver has them): same reference scenes")
    {
        REQUIRE_GPU_ALLOWED();
        std::unique_ptr<Device> hardware = rayQueryDevice();
        if (hardware == nullptr)
        {
            MESSAGE("no hardware ray query (or lavapipe 128 bits, G1095): hardware path not compared");
            return;
        }
        Gpu gpu(std::move(hardware));
        if (!lightmapperOn(*gpu))
            return;
        auto context = contextOf(*gpu);
        auto tracer = gpuTracer(*context);
        std::vector<glm::vec3> radiance(furnacePoints().size());
        REQUIRE(tracer->bake(whiteFurnace(glm::vec3(0.5f), glm::vec3(1.0f)), furnacePoints(), paths(16, 1), radiance).has_value());
        CHECK(tracer->stats().mode == rd::RayTracingMode::kHardware);
        compareReferenceScenes(gpu, "vulkan hardware");
    }

    TEST_CASE("M10bis-L14 GPU lightmapper determinism: same bytes twice, with a new tracer and with any batch size")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            SKIP_TEST_IF_NULL(gpu.device.get(), "GPU device");
            if (!lightmapperOn(*gpu))
                continue;
            auto context = contextOf(*gpu);
            const rd::LightmapScene scene = cornellBox();
            const std::vector<rd::LightmapSurfacePoint> points = cornellPoints(10);
            rd::LightmapSettings settings = paths(64, 3);
            settings.seed = 0x1234567890abcdefull;
            auto tracer = gpuTracer(*context);
            const Outputs a = bakeAll(*tracer, scene, points, settings);
            const Outputs b = bakeAll(*tracer, scene, points, settings);
            CHECK(sameBytes(a, b));
            // Un point par lot (raysPerDispatch = 1, plus petit que les rayons d'un point ; revue de la PR #152) : les 100 premiers
            // points (la graine d'un point est son index global) donnent les octets de la cuisson d'un lot.
            auto other = gpuTracer(*context, {.raysPerDispatch = 1});
            const std::vector<rd::LightmapSurfacePoint> first(points.begin(), points.begin() + 100);
            const Outputs c = bakeAll(*other, scene, first, settings);
            CHECK(other->stats().dispatches == first.size());
            const auto prefix = [](const Outputs &o, std::size_t n)
            {
                return Outputs{{o.radiance.begin(), o.radiance.begin() + static_cast<std::ptrdiff_t>(n)},
                               {o.validity.begin(), o.validity.begin() + static_cast<std::ptrdiff_t>(n)},
                               {o.indirect.begin(), o.indirect.begin() + static_cast<std::ptrdiff_t>(n)},
                               {o.variance.begin(), o.variance.begin() + static_cast<std::ptrdiff_t>(n)}};
            };
            CHECK(tracer->stats().dispatches == 2u); // bilan cumulé : deux cuissons d'un lot
            CHECK(tracer->stats().bakes == 2u);
            tracer->resetStats();
            CHECK(tracer->stats().bakes == 0u);
            CHECK(sameBytes(prefix(a, first.size()), c));
            // Graine : une autre graine change les octets (le hachage la lit), comme sur CPU.
            settings.seed = 1;
            const Outputs d = bakeAll(*tracer, scene, points, settings);
            CHECK_FALSE(sameBytes(a.radiance, d.radiance));
            gpu->waitIdle();
            gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("M10bis-L14 GPU lightmapper fallback and errors: no compute -> CPU with a message; same errors as the CPU tracer")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            SKIP_TEST_IF_NULL(gpu.device.get(), "GPU device");
            // Périphérique réel : kGpu et kAuto donnent le GPU s'il le permet (règle 11 ; sinon le CPU, avec la raison), kCpu le CPU.
            const bool supported = rd::gpuLightmapperSupported(gpu->capabilities());
            {
                auto context = contextOf(*gpu);
                for (const rd::Lightmapper wanted : {rd::Lightmapper::kCpu, rd::Lightmapper::kGpu, rd::Lightmapper::kAuto})
                {
                    rd::LightmapSettings settings;
                    settings.lightmapper = wanted;
                    const rd::LightmapTracerChoice choice = rd::makeLightmapTracer(settings, context.get(), nullptr);
                    REQUIRE(choice.tracer != nullptr);
                    const bool onGpu = wanted != rd::Lightmapper::kCpu && supported;
                    CHECK(choice.used == (onGpu ? rd::Lightmapper::kGpu : rd::Lightmapper::kCpu));
                    CHECK((dynamic_cast<rd::GpuLightmapTracer *>(choice.tracer.get()) != nullptr) == onGpu);
                    CHECK(choice.reason.empty() == (wanted == rd::Lightmapper::kCpu || supported));
                }
            }
            // Même périphérique annoncé sans compute (CountingDevice) : repli sur le CPU, raison donnée ; création refusée.
            {
                tests::CountingDevice counting(*gpu.device);
                Capabilities caps = gpu->capabilities();
                caps.compute = false;
                counting.capabilitiesOverride = caps;
                auto context = contextOf(counting);
                for (const rd::Lightmapper wanted : {rd::Lightmapper::kGpu, rd::Lightmapper::kAuto})
                {
                    rd::LightmapSettings settings;
                    settings.lightmapper = wanted;
                    const rd::LightmapTracerChoice choice = rd::makeLightmapTracer(settings, context.get(), nullptr);
                    REQUIRE(choice.tracer != nullptr);
                    CHECK(choice.used == rd::Lightmapper::kCpu);
                    CHECK(choice.reason.find("no compute") != std::string::npos);
                }
                CHECK((rd::GpuLightmapTracer::create(*context).error().code == core::ErrorCode::kUnsupported));
            }
            if (!lightmapperOn(*gpu))
                continue;
            // Erreurs de CpuLightmapTracer::bake : tailles, réglages, sommet non fini ; sans point ni triangle : rien à faire.
            auto context = contextOf(*gpu);
            auto tracer = gpuTracer(*context);
            const rd::LightmapScene scene = cornellBox();
            const std::vector<rd::LightmapSurfacePoint> points = cornellFace(kBottom, 3);
            std::vector<glm::vec3> radiance(points.size());
            std::vector<glm::vec3> shortRadiance(points.size() - 1);
            CHECK((tracer->bake(scene, points, paths(8, 1), shortRadiance).error().code == core::ErrorCode::kInvalidArgument));
            rd::LightmapSettings wrong = paths(8, 1);
            wrong.bounces = 17;
            CHECK((tracer->bake(scene, points, wrong, radiance).error().code == core::ErrorCode::kInvalidArgument));
            rd::LightmapScene broken = scene;
            broken.triangles[0].positions[1].x = std::numeric_limits<float>::quiet_NaN();
            CHECK((tracer->bake(broken, points, paths(8, 1), radiance).error().code == core::ErrorCode::kInvalidArgument));
            CHECK(tracer->bake(scene, {}, paths(8, 1), std::span<glm::vec3>{}).has_value());
            // Scène vide (ni triangle ni lumière) avec un ciel : ciel entier, aucun rebond, comme le CPU.
            rd::LightmapScene open;
            open.sky.ambient = glm::vec3(0.25f, 0.5f, 1.0f);
            const Outputs cpu = bakeCpu(open, points, paths(8, 2));
            const Outputs gpuOut = bakeAll(*tracer, open, points, paths(8, 2));
            for (std::size_t i = 0; i < points.size(); ++i)
            {
                CHECK(gpuOut.radiance[i] == cpu.radiance[i]);
                CHECK(gpuOut.validity[i] == 1);
            }
            gpu->waitIdle();
            gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("M10bis-L14 indicative bake time: CPU (all cores) vs GPU on the Cornell box, Medium settings (no threshold)")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            SKIP_TEST_IF_NULL(gpu.device.get(), "GPU device");
            if (!lightmapperOn(*gpu))
                continue;
            auto context = contextOf(*gpu);
            auto tracer = gpuTracer(*context);
            const rd::LightmapScene scene = cornellBox();
            const std::vector<rd::LightmapSurfacePoint> points = cornellPoints(24); // 2 880 points
            const rd::LightmapSettings settings = rd::LightmapSettings::fromQuality(rd::LightmapQuality::kMedium);
            const auto warm = std::chrono::steady_clock::now();
            (void)bakeAll(*tracer, scene, cornellFace(kBottom, 2), settings); // programme compilé avant la mesure
            const double firstMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - warm).count();
            tracer->resetStats();
            core::TaskSystem tasks;
            rd::CpuLightmapTracer cpuTracer(&tasks);
            const auto t0 = std::chrono::steady_clock::now();
            const Outputs cpu = bakeAll(cpuTracer, scene, points, settings);
            const auto t1 = std::chrono::steady_clock::now();
            const Outputs gpuOut = bakeAll(*tracer, scene, points, settings);
            const auto t2 = std::chrono::steady_clock::now();
            const double cpuMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
            const double gpuMs = std::chrono::duration<double, std::milli>(t2 - t1).count();
            const Gap gap = gapOf(cpu.radiance, gpuOut.radiance, 0.01);
            MESSAGE(std::string(tests::backendName(backend)), " on ", gpu->capabilities().deviceName, ": Cornell box, ", points.size(),
                    " points, Medium (64 samples, 2 bounces): CPU ", cpuMs, " ms (", tasks.threadCount(), " threads), GPU ", gpuMs,
                    " ms (build ", tracer->stats().buildMs, " ms, trace ", tracer->stats().traceMs, " ms, ", tracer->stats().dispatches,
                    " batch(es)); first bake of 4 points (program compiled) ", firstMs, " ms; ", gap.within, " / ", gap.points,
                    " points within 1 %, bias ", gap.bias * 100.0, " %");
            CHECK(gap.bias <= 0.01);
            gpu->waitIdle();
            gpu.expectNoValidationErrors();
        }
    }
}
