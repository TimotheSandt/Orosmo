// REN-15 (M10 L3) : réflexions écran. Suite CPU « renderer/ssr » : réglages, atténuations, rayon en espace écran, pyramide et
// marches de référence (linéaire et Hi-Z) sur une scène calculée analytiquement. Suite GPU « renderer/ssr/gpu » : un sol miroir
// sous un cube rouge, rendu par SceneRenderer avec et sans SsrFeature (marches linéaire et Hi-Z), un rayon qui sort de l'écran
// retombe sur l'IBL ; coût GPU des passes mesuré. Sur chaque backend, validation à 0.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/gpu_fixture.hpp"

#include <orosmo/assets/render_model.hpp>
#include <orosmo/core/profiler.hpp>
#include <orosmo/renderer/camera.hpp>
#include <orosmo/renderer/gpu_timer.hpp>
#include <orosmo/renderer/ibl.hpp>
#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/mesh.hpp>
#include <orosmo/renderer/pipeline_cache.hpp>
#include <orosmo/renderer/post_effects.hpp>
#include <orosmo/renderer/scene_renderer.hpp>
#include <orosmo/renderer/ssr.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
namespace as = orosmo::assets;
namespace rd = orosmo::renderer;
namespace core = orosmo::core;
namespace rhi = orosmo::rhi;

namespace
{

fs::path shaderDir() { return tests::repoRoot(__FILE__) / "shaders" / "rhi"; }

// ── Scène analytique du CPU : sol y = -1, mur z = -6 (x dans [-1, 1], y dans [-1, 1]), caméra à l'origine vers -z ──────
struct CpuScene
{
    rd::Camera camera;
    glm::mat4 projection{1.0f};
    glm::mat4 inverseProjection{1.0f};
    rd::SsrDepthImage depth;
    float nearZ = 0.0f;

    CpuScene(std::uint32_t width, std::uint32_t height)
    {
        camera.setAspect(width, height);
        camera.setFovDegrees(60.0f);
        projection = camera.projectionMatrix();
        inverseProjection = glm::inverse(projection);
        nearZ = viewAt(glm::vec2(0.5f), 1.0f).z;
        depth.width = width;
        depth.height = height;
        depth.depth.assign(std::size_t{width} * height, 0.0f);
        for (std::uint32_t y = 0; y < height; ++y)
        {
            for (std::uint32_t x = 0; x < width; ++x)
            {
                const glm::vec2 uv((x + 0.5f) / width, (y + 0.5f) / height);
                const glm::vec3 dir = glm::normalize(viewAt(uv, 0.5f));
                float best = 0.0f;
                if (dir.y < 0.0f) // sol
                {
                    const float s = -1.0f / dir.y;
                    best = -(dir * s).z;
                }
                if (dir.z < 0.0f) // mur
                {
                    const float s = -6.0f / dir.z;
                    const glm::vec3 p = dir * s;
                    if (std::abs(p.x) <= 1.0f && p.y >= -1.0f && p.y <= 1.0f && (best == 0.0f || 6.0f < best))
                    {
                        best = 6.0f;
                    }
                }
                depth.depth[std::size_t{y} * width + x] = best;
            }
        }
    }

    // Point en espace de vue à `uv` sur le plan NDC z = `ndcZ`.
    glm::vec3 viewAt(const glm::vec2 &uv, float ndcZ) const
    {
        const glm::vec4 p = inverseProjection * glm::vec4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, ndcZ, 1.0f);
        return glm::vec3(p) / p.w;
    }

    // Rayon réfléchi par le sol au pixel `uv` (le sol a la normale +y).
    rd::SsrRay floorRay(const glm::vec2 &uv) const
    {
        const glm::vec3 dir = glm::normalize(viewAt(uv, 0.5f));
        const glm::vec3 point = dir * (-1.0f / dir.y);
        const glm::vec3 reflected = glm::reflect(dir, glm::vec3(0, 1, 0));
        return rd::ssrMakeRay(point + glm::vec3(0, 0.002f, 0), reflected, projection, 50.0f, nearZ);
    }
};

// ── M10 bis : scène du CPU avec un obstacle. Sol y = -1, mur z = -6 (x dans [-2, 2], y dans [-1, 3]) et une carte flottante
// face à la caméra (z = -2,2, x dans [-0,25, 0,25], y dans [-0,85, -0,1]) : les rayons du sol juste devant elle passent dessous,
// puis derrière elle à l'écran (plus loin qu'elle, de plus que l'épaisseur), avant de toucher le mur. Comme la sphère de la scène
// `lighting` : la marche Hi-Z d'avant (pyramide la plus proche seule) y avançait texel par texel et épuisait ses itérations.
struct OccluderScene
{
    rd::Camera camera;
    glm::mat4 projection{1.0f};
    glm::mat4 inverseProjection{1.0f};
    rd::SsrDepthImage depth;
    float nearZ = 0.0f;

    OccluderScene(std::uint32_t width, std::uint32_t height)
    {
        camera.setAspect(width, height);
        camera.setFovDegrees(60.0f);
        projection = camera.projectionMatrix();
        inverseProjection = glm::inverse(projection);
        nearZ = viewAt(glm::vec2(0.5f), 1.0f).z;
        depth.width = width;
        depth.height = height;
        depth.depth.assign(std::size_t{width} * height, 0.0f);
        for (std::uint32_t y = 0; y < height; ++y)
        {
            for (std::uint32_t x = 0; x < width; ++x)
            {
                const glm::vec2 uv((x + 0.5f) / width, (y + 0.5f) / height);
                const glm::vec3 dir = glm::normalize(viewAt(uv, 0.5f));
                float best = 0.0f;
                const auto keep = [&best](float d)
                {
                    if (d > 0.0f && (best == 0.0f || d < best))
                    {
                        best = d;
                    }
                };
                if (dir.y < 0.0f)
                {
                    keep(-(dir * (-1.0f / dir.y)).z);
                }
                if (dir.z < 0.0f)
                {
                    const glm::vec3 wall = dir * (-6.0f / dir.z);
                    if (std::abs(wall.x) <= 2.0f && wall.y >= -1.0f && wall.y <= 3.0f)
                    {
                        keep(6.0f);
                    }
                    const glm::vec3 card = dir * (-2.2f / dir.z);
                    if (std::abs(card.x) <= 0.25f && card.y >= -0.85f && card.y <= -0.1f)
                    {
                        keep(2.2f);
                    }
                }
                depth.depth[std::size_t{y} * width + x] = best;
            }
        }
    }

    glm::vec3 viewAt(const glm::vec2 &uv, float ndcZ) const
    {
        const glm::vec4 p = inverseProjection * glm::vec4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, ndcZ, 1.0f);
        return glm::vec3(p) / p.w;
    }

    // Rayon réfléchi par le sol au centre du pixel (x, y) ; invalide si ce pixel n'est pas le sol.
    rd::SsrRay floorRay(std::uint32_t x, std::uint32_t y) const
    {
        const glm::vec2 uv((x + 0.5f) / depth.width, (y + 0.5f) / depth.height);
        const glm::vec3 dir = glm::normalize(viewAt(uv, 0.5f));
        if (!(dir.y < 0.0f))
        {
            return {};
        }
        const glm::vec3 point = dir * (-1.0f / dir.y);
        if (std::abs(-point.z - depth.at(x, y)) > 1e-3f * -point.z) // la carte ou le mur devant
        {
            return {};
        }
        const glm::vec3 reflected = glm::reflect(dir, glm::vec3(0, 1, 0));
        return rd::ssrMakeRay(point + glm::vec3(0, 0.002f, 0), reflected, projection, 50.0f, nearZ);
    }
};

// ── Scène du GPU : un sol miroir (y = 0) sous un cube rouge, la caméra au-dessus et en arrière ─────────────────────────
constexpr std::uint32_t kSize = 64;

rd::MeshData box(const glm::vec3 &center, const glm::vec3 &half, const glm::vec3 &color, const std::string &name)
{
    rd::MeshData d;
    d.attributeSizes = {3, 3, 3};
    d.name = name;
    const glm::vec3 axes[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (int a = 0; a < 3; ++a)
    {
        for (const float sign : {-1.0f, 1.0f})
        {
            const glm::vec3 n = axes[a] * sign;
            const glm::vec3 u = axes[(a + 1) % 3];
            const glm::vec3 v = axes[(a + 2) % 3] * sign; // orientation : u × v = n
            const auto base = static_cast<std::uint32_t>(d.vertices.size() / 9);
            for (const glm::vec2 c : {glm::vec2(-1, -1), glm::vec2(1, -1), glm::vec2(1, 1), glm::vec2(-1, 1)})
            {
                const glm::vec3 p = center + (n + u * c.x + v * c.y) * half;
                d.vertices.insert(d.vertices.end(), {p.x, p.y, p.z, n.x, n.y, n.z, color.r, color.g, color.b});
            }
            d.indices.insert(d.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
        }
    }
    return d;
}

rd::MeshData floorQuad(const glm::vec3 &color)
{
    rd::MeshData d;
    d.attributeSizes = {3, 3, 3};
    d.name = "ssr.floor";
    const float h = 20.0f;
    d.vertices = {-h, 0, h,  0, 1, 0, color.r, color.g, color.b, h,  0, h,  0, 1, 0, color.r, color.g, color.b,
                  h,  0, -h, 0, 1, 0, color.r, color.g, color.b, -h, 0, -h, 0, 1, 0, color.r, color.g, color.b};
    d.indices = {0, 1, 2, 0, 2, 3};
    return d;
}

struct SsrScene
{
    Gpu gpu;
    std::unique_ptr<rd::ShaderLibrary> library;
    std::unique_ptr<rd::PipelineCache> pipelines;
    std::unique_ptr<rd::SceneRenderer> renderer;
    std::shared_ptr<rd::PostContext> post;
    std::optional<rd::LightManager> lights;
    std::unique_ptr<rd::PbrShaderCache> shaders;
    std::shared_ptr<rd::PbrDefaults> defaults;
    std::unique_ptr<as::TextureCache> textures;
    rd::IblFeature *ibl = nullptr;
    rd::SsrFeature *ssr = nullptr;
    rd::Camera camera;

    explicit SsrScene(Backend backend) : gpu(backend, {kSize, kSize})
    {
        if (!gpu.device)
        {
            return;
        }
        library = std::make_unique<rd::ShaderLibrary>(*gpu.device);
        pipelines = std::make_unique<rd::PipelineCache>(*gpu.device);
        auto created = rd::SceneRenderer::create(*gpu.device, *library, *pipelines, {.shaderDirectory = shaderDir()});
        REQUIRE(created.has_value());
        renderer = std::move(*created);
        renderer->setOutputResolution(kSize, kSize);
        auto made = rd::PostContext::create(*gpu.device, *library, *pipelines, shaderDir());
        REQUIRE(made.has_value());
        post = *made;
        auto l = rd::LightManager::create(*gpu.device);
        REQUIRE(l.has_value());
        lights.emplace(std::move(*l));
        lights->setAmbientLight(glm::vec3(1.0f), 1.0f);
        REQUIRE(lights->upload().has_value());
        renderer->setLights(&*lights);
        camera.setAspect(kSize, kSize);
        camera.setFovDegrees(60.0f);
        camera.setPosition({0.0f, 1.5f, 4.0f});
        camera.lookAt({0.0f, 0.3f, 0.0f});
    }
    ~SsrScene()
    {
        renderer.reset();
        post.reset();
    }

    void addIbl(const glm::vec3 &environment)
    {
        rd::IblSettings s;
        s.cubeSize = 16;
        s.mipLevels = 3;
        s.samples = 16;
        s.brdfLutSize = 32;
        auto feature = rd::IblFeature::create(*gpu.device, *library, *pipelines, shaderDir(), s);
        REQUIRE(feature.has_value());
        REQUIRE((*feature)->setEnvironment(rd::uniformEquirect(environment, 32, 16)).has_value());
        auto added = renderer->addFeature(std::move(*feature));
        REQUIRE(added.has_value());
        ibl = static_cast<rd::IblFeature *>(*added);
        shaders = std::make_unique<rd::PbrShaderCache>(*library, shaderDir());
        auto d = rd::PbrDefaults::create(*gpu.device);
        REQUIRE(d.has_value());
        defaults = *d;
        textures = std::make_unique<as::TextureCache>(*gpu.device);
    }

    void addSsr(bool hiZ)
    {
        auto feature = rd::SsrFeature::create(post);
        INFO((feature ? std::string() : feature.error().message));
        REQUIRE(feature.has_value());
        (*feature)->settings().preferHiZ = hiZ;
        (*feature)->settings().steps = 64;
        (*feature)->settings().edgeFade = 0.05f;
        auto added = renderer->addFeature(std::move(*feature));
        INFO((added ? std::string() : added.error().message));
        REQUIRE(added.has_value());
        ssr = static_cast<rd::SsrFeature *>(*added);
    }

    // Sol PBR (métal blanc lisse, lit l'IBL) pour la suite IBL.
    as::RenderModel pbrFloor()
    {
        as::Model m;
        as::MeshPrimitive p;
        const float h = 20.0f;
        p.positions = {{-h, 0, h}, {h, 0, h}, {h, 0, -h}, {-h, 0, -h}};
        p.normals.assign(4, orosmo::core::Vec3(0, 1, 0));
        p.uv0 = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        p.indices = {0, 1, 2, 0, 2, 3};
        p.material = 0;
        m.meshes.push_back({"floor", {p}});
        as::MaterialData mat;
        mat.name = "ssr.mirror";
        mat.baseColorFactor = {1, 1, 1, 1};
        mat.metallicFactor = 1.0f;
        mat.roughnessFactor = 0.0f;
        m.materials.push_back(mat);
        m.nodes.resize(1);
        m.nodes[0].mesh = 0;
        m.scenes.push_back({"s", {0}});
        m.defaultScene = 0;
        as::RenderModelOptions options;
        options.sourceKey = "ssr.mirror";
        options.extraDefines = rd::iblDefines(); // plus les AOV que lisent les effets enregistrés (le modèle a ses programmes)
        const std::vector<rd::Define> aov = renderer->aovShaderDefines();
        options.extraDefines.insert(options.extraDefines.end(), aov.begin(), aov.end());
        auto model = as::RenderModel::create(*gpu.device, m, *textures, *shaders, defaults, options);
        INFO((model ? std::string() : model.error().message));
        REQUIRE(model.has_value());
        return std::move(*model);
    }

    // Une image (ou plusieurs) : le sol (`floor` ou le modèle PBR) et le cube.
    TextureHandle render(rd::Mesh *floor, as::RenderModel *pbr, rd::Mesh &cube, int frames = 1)
    {
        const TextureHandle out = gpu.target(Format::kRGBA8Unorm, {kSize, kSize}, "ssr.output");
        for (int i = 0; i < frames; ++i)
        {
            gpu.run(
                [&](CommandEncoder &e)
                {
                    REQUIRE(renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                    REQUIRE(renderer->setCamera(camera).has_value());
                    if (floor != nullptr)
                    {
                        REQUIRE(renderer->drawMesh(*floor).has_value());
                    }
                    if (pbr != nullptr)
                    {
                        auto drawn = pbr->draw(*renderer, camera);
                        INFO((drawn ? std::string() : drawn.error().message));
                        REQUIRE(drawn.has_value());
                    }
                    REQUIRE(renderer->drawMesh(cube).has_value());
                    auto ended = renderer->endFrame({out, Format::kRGBA8Unorm, {kSize, kSize}});
                    INFO((ended ? std::string() : ended.error().message));
                    REQUIRE(ended.has_value());
                });
        }
        return out;
    }

    // Pixel (x, y) du sol où se reflète le cube : projection du symétrique du centre du cube par rapport au sol.
    std::pair<int, int> reflectionPixel(const glm::vec3 &cubeCenter) const
    {
        const glm::vec4 clip = camera.matrix() * glm::vec4(cubeCenter.x, -cubeCenter.y, cubeCenter.z, 1.0f);
        const glm::vec2 ndc = glm::vec2(clip) / clip.w;
        return {static_cast<int>((ndc.x * 0.5f + 0.5f) * kSize), static_cast<int>((0.5f - ndc.y * 0.5f) * kSize)};
    }
};

std::unique_ptr<rd::Mesh> makeMesh(SsrScene &scene, const rd::MeshData &data)
{
    auto mesh = rd::Mesh::create(*scene.gpu.device, data);
    INFO((mesh ? std::string() : mesh.error().message));
    REQUIRE(mesh.has_value());
    return std::make_unique<rd::Mesh>(std::move(*mesh));
}

} // namespace

TEST_SUITE("renderer/ssr")
{
    TEST_CASE("SSR settings: quality steps, trace choice by capability (rule 11), names")
    {
        CHECK(rd::ssrStepsFor(rd::SsrQuality::kLow) == 16);
        CHECK(rd::ssrStepsFor(rd::SsrQuality::kMedium) == 32);
        CHECK(rd::ssrStepsFor(rd::SsrQuality::kHigh) == 64);
        rhi::Capabilities caps;
        rd::SsrSettings s;
        caps.compute = true;
        CHECK((rd::ssrTraceFor(caps, s) == rd::SsrTrace::kHiZ));
        s.preferHiZ = false;
        CHECK((rd::ssrTraceFor(caps, s) == rd::SsrTrace::kLinear));
        s.preferHiZ = true;
        caps.compute = false; // sans compute : pas de pyramide, marche linéaire
        CHECK((rd::ssrTraceFor(caps, s) == rd::SsrTrace::kLinear));
        CHECK(std::string(rd::toString(rd::SsrTrace::kHiZ)) == "hi-z");
        CHECK(std::string(rd::toString(rd::SsrTrace::kLinear)) == "linear");
        CHECK(rd::ssrHiZIterations(64) == 128); // M10 bis : deux itérations Hi-Z par pas
        CHECK(rd::ssrHiZIterations(0) == 2);
        CHECK(rd::ssrHiZIterations(1000) == 512);
        const rd::SsrSettings defaults;
        CHECK(defaults.maxRoughness <= 0.5f); // le matériau par défaut de mesh.frag (rugosité 0,5) ne reflète rien
        CHECK(defaults.guideSpacing == 1);    // rayons guides éteints : ils peuvent manquer un reflet étroit (G1353)
    }

    TEST_CASE("SSR fades: roughness (full, linear, none), screen edges, end of the ray")
    {
        CHECK(rd::ssrRoughnessFade(0.0f, 0.3f, 0.5f) == doctest::Approx(1.0f));
        CHECK(rd::ssrRoughnessFade(0.3f, 0.3f, 0.5f) == doctest::Approx(1.0f));
        CHECK(rd::ssrRoughnessFade(0.4f, 0.3f, 0.5f) == doctest::Approx(0.5f));
        CHECK(rd::ssrRoughnessFade(0.5f, 0.3f, 0.5f) == 0.0f); // au seuil : aucune réflexion
        CHECK(rd::ssrRoughnessFade(0.9f, 0.3f, 0.5f) == 0.0f);
        CHECK(rd::ssrRoughnessFade(0.0f, 0.3f, 0.0f) == 0.0f);                  // seuil nul : jamais
        CHECK(rd::ssrRoughnessFade(0.2f, 0.8f, 0.5f) == doctest::Approx(1.0f)); // début au-delà du seuil : borné
        CHECK(rd::ssrRoughnessFade(std::nanf(""), 0.3f, 0.5f) == 0.0f);

        CHECK(rd::ssrEdgeFade({0.5f, 0.5f}, 0.1f) == doctest::Approx(1.0f));
        CHECK(rd::ssrEdgeFade({0.05f, 0.5f}, 0.1f) == doctest::Approx(0.5f));
        CHECK(rd::ssrEdgeFade({0.5f, 0.98f}, 0.1f) == doctest::Approx(0.2f));
        CHECK(rd::ssrEdgeFade({0.0f, 0.5f}, 0.1f) == 0.0f);
        CHECK(rd::ssrEdgeFade({-0.01f, 0.5f}, 0.1f) == 0.0f); // hors de l'écran
        CHECK(rd::ssrEdgeFade({0.01f, 0.5f}, 0.0f) == 1.0f);  // sans bord

        CHECK(rd::ssrDistanceFade(0.0f) == 1.0f);
        CHECK(rd::ssrDistanceFade(0.75f) == doctest::Approx(1.0f));
        CHECK(rd::ssrDistanceFade(0.875f) == doctest::Approx(0.5f));
        CHECK(rd::ssrDistanceFade(1.0f) == 0.0f);

        // M10 bis : profondeur derrière la surface touchée (entière jusqu'à la moitié de l'épaisseur, nulle à l'épaisseur).
        CHECK(rd::ssrThicknessFade(0.0f, 0.5f) == 1.0f);
        CHECK(rd::ssrThicknessFade(0.25f, 0.5f) == 1.0f);
        CHECK(rd::ssrThicknessFade(0.375f, 0.5f) == doctest::Approx(0.5f));
        CHECK(rd::ssrThicknessFade(0.5f, 0.5f) == 0.0f);
        CHECK(rd::ssrThicknessFade(0.3f, 0.5f) > rd::ssrThicknessFade(0.4f, 0.5f));
        CHECK(rd::ssrThicknessFade(0.0f, 0.0f) == 1.0f); // sans épaisseur : seulement un touché exact
        CHECK(rd::ssrThicknessFade(0.01f, 0.0f) == 0.0f);
        // Rayon qui revient vers la caméra (z de vue > 0) : s'éteint de 0,25 à 0,75 ; qui s'en éloigne : entier.
        CHECK(rd::ssrTowardCameraFade(-1.0f) == 1.0f);
        CHECK(rd::ssrTowardCameraFade(0.25f) == 1.0f);
        CHECK(rd::ssrTowardCameraFade(0.5f) == doctest::Approx(0.5f));
        CHECK(rd::ssrTowardCameraFade(0.75f) == 0.0f);
        CHECK(rd::ssrTowardCameraFade(1.0f) == 0.0f);
        // Cône du reflet : rugosité² × longueur à l'écran, borné ; un miroir n'est pas flou.
        CHECK(rd::ssrConeRadius(0.0f, 300.0f) == 0.0f);
        CHECK(rd::ssrConeRadius(0.15f, 100.0f) == doctest::Approx(2.25f));
        CHECK(rd::ssrConeRadius(0.5f, 1000.0f) == rd::kSsrMaxConeRadius);
        CHECK(rd::ssrConeRadius(0.3f, -5.0f) == 0.0f);
        CHECK(rd::ssrConeRadius(2.0f, 4.0f) == doctest::Approx(4.0f)); // rugosité bornée à 1
    }

    TEST_CASE("SSR split-sum approximation: a smooth white metal reflects nearly everything; rough and dielectric reflect less")
    {
        const glm::vec3 metal = rd::ssrEnvBrdfApprox(glm::vec3(1.0f), 0.0f, 1.0f);
        CHECK(metal.r == doctest::Approx(1.0f).epsilon(0.02));
        const glm::vec3 dielectric = rd::ssrEnvBrdfApprox(glm::vec3(0.04f), 0.0f, 1.0f);
        CHECK(dielectric.r == doctest::Approx(0.04f).epsilon(0.25));
        CHECK(rd::ssrEnvBrdfApprox(glm::vec3(0.04f), 0.0f, 0.05f).r > dielectric.r); // Fresnel : plus fort en rasant
        CHECK(rd::ssrEnvBrdfApprox(glm::vec3(1.0f), 0.8f, 1.0f).r < metal.r);
    }

    TEST_CASE("SSR ray: screen end points, perspective-correct depth, clipped at the screen and before the near plane")
    {
        CpuScene scene(64, 48);
        const glm::vec3 origin(0.0f, -1.0f, -4.0f);
        const glm::vec3 up = glm::normalize(glm::vec3(0.0f, 1.0f, -0.3f)); // plus raide que le bord haut du champ (30°)
        const rd::SsrRay ray = rd::ssrMakeRay(origin, up, scene.projection, 10.0f, scene.nearZ);
        REQUIRE(ray.valid);
        CHECK(rd::ssrRayDepth(ray, 0.0f) == doctest::Approx(4.0f));
        CHECK(rd::ssrRayDepth(ray, 1.0f) == doctest::Approx(4.0f + 10.0f * up.z * -1.0f));
        // Le milieu en espace écran n'est pas le milieu en profondeur (perspective) ; t à la profondeur inverse la fonction.
        const float mid = rd::ssrRayDepth(ray, 0.5f);
        CHECK(mid != doctest::Approx(4.0f + 5.0f * -up.z));
        CHECK(rd::ssrRayTAtDepth(ray, mid, -1.0f) == doctest::Approx(0.5f));
        CHECK(ray.leavesScreen); // monte vers le haut de l'écran : en sort avant 10 m
        CHECK(ray.tMax < 1.0f);
        const glm::vec2 top = ray.s0 + (ray.s1 - ray.s0) * ray.tMax;
        CHECK(top.y == doctest::Approx(0.0f).epsilon(1e-4));

        const rd::SsrRay toward = rd::ssrMakeRay(origin, glm::vec3(0, 0, 1), scene.projection, 100.0f, scene.nearZ);
        REQUIRE(toward.valid);
        CHECK(rd::ssrRayDepth(toward, 1.0f) > -scene.nearZ);                                                // s'arrête avant le plan proche
        CHECK_FALSE(rd::ssrMakeRay(glm::vec3(0, 0, 0.5f), up, scene.projection, 10.0f, scene.nearZ).valid); // derrière la caméra
    }

    TEST_CASE(
        "G1411 SSR reads the scene depth: linear depth from the reverse-Z depth, in perspective and in orthographic; no geometry stays 0")
    {
        rd::Camera camera;
        camera.setAspect(160, 90);
        camera.setNearPlane(0.1f);
        camera.setFarPlane(500.0f);
        for (const bool orthographic : {false, true})
        {
            CAPTURE(orthographic);
            if (orthographic)
            {
                camera.setOrthographic(8.0f);
            }
            const glm::mat4 projection = camera.projectionMatrix();
            REQUIRE(rd::ssrOrthographic(projection) == orthographic);
            const glm::vec2 terms = rd::ssrDepthTerms(projection);
            for (const float z : {0.11f, 0.5f, 3.0f, 40.0f, 480.0f})
            {
                const glm::vec4 clip = projection * glm::vec4(0.0f, 0.0f, -z, 1.0f);
                const float sceneDepth = clip.z / clip.w;
                CHECK(rd::ssrLinearDepth(sceneDepth, terms, orthographic) == doctest::Approx(z).epsilon(1e-3));
                // Ce que la marche compare : plus grand quand la surface est plus près.
                const glm::vec4 nearer = projection * glm::vec4(0.0f, 0.0f, -0.9f * z, 1.0f);
                CHECK(terms.y * (nearer.z / nearer.w) > terms.y * sceneDepth);
            }
            CHECK(rd::ssrLinearDepth(0.0f, terms, orthographic) == 0.0f);
        }
    }

    TEST_CASE("SSR pyramid: nearest depth per cell, empty pixels far, a cell of an odd edge covers the pixels that are left")
    {
        rd::SsrDepthImage image;
        image.width = 5;
        image.height = 3;
        image.depth = {4, 3, 9, 9, 1, //
                       9, 0, 9, 9, 9, //
                       9, 9, 9, 2, 9};
        const std::vector<rd::SsrDepthImage> pyramid = rd::ssrBuildPyramid(image);
        // Case (x, y) du niveau i : les pixels de x << i à (x + 1) << i, bornés à l'image (ssr_hiz.comp).
        REQUIRE(pyramid.size() == 4);
        CHECK(pyramid[0].at(1, 1) == rd::kSsrFar);
        CHECK(pyramid[1].width == 3);
        CHECK(pyramid[1].height == 2);
        CHECK(pyramid[1].at(0, 0) == 3.0f); // colonnes 0-1, lignes 0-1, le pixel vide ne compte pas
        CHECK(pyramid[1].at(1, 0) == 9.0f);
        CHECK(pyramid[1].at(2, 0) == 1.0f); // colonne 4 seule
        CHECK(pyramid[1].at(1, 1) == 2.0f); // ligne 2 seule
        CHECK(pyramid[1].at(2, 1) == 9.0f); // un seul pixel
        CHECK(pyramid[2].width == 2);
        CHECK(pyramid[2].height == 1);
        CHECK(pyramid[2].at(0, 0) == 2.0f);
        CHECK(pyramid[2].at(1, 0) == 1.0f);
        CHECK(pyramid[3].at(0, 0) == 1.0f);

        // M10 bis : la plus lointaine, mêmes cases ; un pixel vide reste 0 (rien à toucher derrière).
        const std::vector<rd::SsrDepthImage> farthest = rd::ssrBuildFarthestPyramid(image);
        REQUIRE(farthest.size() == 4);
        CHECK(farthest[0].at(1, 1) == 0.0f);
        CHECK(farthest[1].width == 3);
        CHECK(farthest[1].at(0, 0) == 9.0f);
        CHECK(farthest[1].at(2, 0) == 9.0f);
        CHECK(farthest[3].at(0, 0) == 9.0f);
        rd::SsrDepthImage empty;
        empty.width = 2;
        empty.height = 2;
        empty.depth = {0, 0, 0, 2};
        CHECK(rd::ssrBuildFarthestPyramid(empty)[1].at(0, 0) == 2.0f);
        CHECK(rd::ssrBuildPyramid(empty)[1].at(0, 0) == 2.0f);
    }

    TEST_CASE("SSR reference traces: floor pixels below a wall hit the wall (linear and Hi-Z agree); a ray beside it misses")
    {
        CpuScene scene(64, 48);
        const std::vector<rd::SsrDepthImage> pyramid = rd::ssrBuildPyramid(scene.depth);
        const std::vector<rd::SsrDepthImage> farthest = rd::ssrBuildFarthestPyramid(scene.depth);
        // Pixel du sol juste sous le pied du mur, au centre : le reflet monte et touche le mur.
        const glm::vec2 floorUv(0.5f + 0.5f / 64.0f, 0.85f);
        REQUIRE(scene.depth.at(32, static_cast<std::uint32_t>(0.85f * 48)) > 0.0f);
        const rd::SsrRay ray = scene.floorRay(floorUv);
        REQUIRE(ray.valid);
        const rd::SsrHit linear = rd::ssrTraceLinear(ray, scene.depth, 64, 0.5f);
        const rd::SsrHit hiZ = rd::ssrTraceHiZ(ray, pyramid, farthest, 64, 0.5f);
        REQUIRE(linear.hit);
        REQUIRE(hiZ.hit);
        INFO("linear uv ", linear.uv.x, " ", linear.uv.y, " (", linear.iterations, " steps); hi-z uv ", hiZ.uv.x, " ", hiZ.uv.y, " (",
             hiZ.iterations, " iterations)");
        for (const rd::SsrHit &hit : {linear, hiZ})
        {
            const auto x = static_cast<std::uint32_t>(hit.uv.x * 64.0f);
            const auto y = static_cast<std::uint32_t>(hit.uv.y * 48.0f);
            CHECK(scene.depth.at(x, std::min(y, 47u)) == doctest::Approx(6.0f).epsilon(0.05)); // sur le mur
            CHECK(rd::ssrRayDepth(ray, hit.t) == doctest::Approx(6.0f).epsilon(0.1));
        }
        CHECK(std::abs(linear.uv.y - hiZ.uv.y) * 48.0f <= 2.0f);
        CHECK(hiZ.iterations <= rd::ssrHiZIterations(64));

        // Pixel du sol hors de l'axe du mur : le reflet monte vers l'horizon sans rien toucher. Sur un sol plat vu à
        // l'horizontale, il reste dans l'écran (il tend vers l'horizon) et s'arrête à la distance maximale.
        const rd::SsrRay miss = scene.floorRay({0.1f, 0.9f});
        REQUIRE(miss.valid);
        CHECK_FALSE(miss.leavesScreen);
        CHECK(miss.tMax == 1.0f);
        CHECK_FALSE(rd::ssrTraceLinear(miss, scene.depth, 64, 0.5f).hit);
        CHECK_FALSE(rd::ssrTraceHiZ(miss, pyramid, farthest, 256, 0.5f).hit);
    }

    TEST_CASE("G1354 SSR Hi-Z: a ray of constant depth touches the surface of its own depth beside it, not only what comes after")
    {
        rd::SsrDepthImage image;
        image.width = 8;
        image.height = 8;
        image.depth.assign(64, 20.0f);
        for (std::size_t y = 0; y < 8; ++y)
        {
            image.depth[y * 8] = 10.0f; // les deux premières colonnes, à la profondeur du rayon
            image.depth[y * 8 + 1] = 10.0f;
        }
        rd::SsrRay ray;
        ray.s0 = {0.5f / 8.0f, 0.5f};
        ray.s1 = {7.5f / 8.0f, 0.5f};
        ray.q0 = ray.q1 = -10.0f;
        ray.tMax = 1.0f;
        ray.valid = true;
        const rd::SsrHit hit = rd::ssrTraceHiZ(ray, rd::ssrBuildPyramid(image), rd::ssrBuildFarthestPyramid(image), 32, 0.5f);
        REQUIRE(hit.hit);
        CHECK(static_cast<int>(hit.uv.x * 8.0f) == 1);
    }
}

TEST_SUITE("renderer/ssr")
{
    TEST_CASE("SSR Hi-Z behind an occluder: every floor ray of the column under a floating card reaches the wall behind it in few "
              "iterations, where the walk without the farthest pyramid ran out (holes, streaks)")
    {
        constexpr std::uint32_t kWidth = 320;
        constexpr std::uint32_t kHeight = 240;
        constexpr std::uint32_t kSteps = 64;
        constexpr float kThickness = 0.1f; // les rayons qui frôlent le bas de la carte la touchent (moins de 0,1 derrière)
        const OccluderScene scene(kWidth, kHeight);
        const std::vector<rd::SsrDepthImage> nearest = rd::ssrBuildPyramid(scene.depth);
        const std::vector<rd::SsrDepthImage> farthest = rd::ssrBuildFarthestPyramid(scene.depth);
        int rays = 0;
        int wallHits = 0;
        int oldMisses = 0;
        std::uint32_t mostIterations = 0;
        std::uint32_t previousY = 0;
        float previousHitY = -1.0f;
        int reversals = 0;
        const std::uint32_t column = kWidth / 2;
        for (std::uint32_t y = kHeight - 1; y > kHeight / 2; --y)
        {
            const rd::SsrRay ray = scene.floorRay(column, y);
            if (!ray.valid)
            {
                continue;
            }
            const rd::SsrHit hit = rd::ssrTraceHiZ(ray, nearest, farthest, kSteps, kThickness);
            if (!hit.hit || rd::ssrRayDepth(ray, hit.t) < 5.0f)
            {
                continue; // touche la carte de face (rayons les plus proches) : pas ce que mesure ce cas
            }
            // Marche d'avant : sans la pyramide lointaine et avec une itération par pas (kSteps / 2 pas = kSteps itérations).
            const rd::SsrHit before = rd::ssrTraceHiZ(ray, nearest, {}, kSteps / 2, kThickness);
            const rd::SsrHit linear = rd::ssrTraceLinear(ray, scene.depth, 256, kThickness);
            ++rays;
            CAPTURE(y);
            CHECK(hit.penetration <= kThickness);
            CHECK(hit.iterations <= rd::ssrHiZIterations(kSteps));
            mostIterations = std::max(mostIterations, hit.iterations);
            const auto hx = static_cast<std::uint32_t>(hit.uv.x * kWidth);
            const auto hy = std::min(static_cast<std::uint32_t>(hit.uv.y * kHeight), kHeight - 1);
            if (scene.depth.at(hx, hy) == doctest::Approx(6.0f))
            {
                ++wallHits;
            }
            REQUIRE(linear.hit); // la marche linéaire, à pas fins, touche le même point du mur
            CHECK(std::abs(linear.uv.y - hit.uv.y) * kHeight <= 2.0f);
            if (!before.hit)
            {
                ++oldMisses;
            }
            // Plus le point du sol est loin (y diminue), plus le point du mur reflété est bas (uv.y augmente), sans retour.
            if (previousHitY >= 0.0f && y + 1 == previousY && hit.uv.y < previousHitY - 0.5f / kHeight)
            {
                ++reversals;
            }
            previousY = y;
            previousHitY = hit.uv.y;
        }
        INFO("rays under the card ", rays, ", wall hits ", wallHits, ", misses of the old walk ", oldMisses, ", most iterations ",
             mostIterations);
        REQUIRE(rays >= 10);
        CHECK(wallHits == rays);
        CHECK(reversals == 0);
        CHECK(oldMisses > rays / 2);    // avant : la plupart des rayons s'arrêtaient derrière la carte (repli sur l'environnement)
        CHECK(mostIterations < kSteps); // moins que le budget d'avant (35 à 47 ici) : la carte est sautée, pas traversée
    }
}

TEST_SUITE("renderer/ssr")
{
    TEST_CASE("SSR Hi-Z skips nothing it should hit: every floor ray gives the hit of the walk without a pyramid (texel by texel), in far "
              "fewer iterations")
    {
        for (const auto &[width, height] : {std::pair{320u, 240u}, std::pair{143u, 169u}}) // la seconde : tailles impaires à chaque niveau
        {
            CAPTURE(width);
            const OccluderScene scene(width, height);
            const std::vector<rd::SsrDepthImage> nearest = rd::ssrBuildPyramid(scene.depth);
            const std::vector<rd::SsrDepthImage> farthest = rd::ssrBuildFarthestPyramid(scene.depth);
            constexpr float kThickness = 0.1f;
            int rays = 0;
            int hits = 0;
            int differences = 0;
            std::uint64_t iterations = 0;
            std::uint64_t texelIterations = 0;
            for (std::uint32_t y = 0; y < height; ++y)
            {
                for (std::uint32_t x = 0; x < width; ++x)
                {
                    const rd::SsrRay ray = scene.floorRay(x, y);
                    if (!ray.valid)
                    {
                        continue;
                    }
                    const rd::SsrHit hit = rd::ssrTraceHiZ(ray, nearest, farthest, 256, kThickness);
                    const rd::SsrHit texel = // un seul niveau : la même marche, sans rien sauter
                        rd::ssrTraceHiZ(ray, std::span(nearest).first(1), std::span(farthest).first(1), 256, kThickness);
                    ++rays;
                    hits += hit.hit ? 1 : 0;
                    iterations += hit.iterations;
                    texelIterations += texel.iterations;
                    const glm::vec2 apart = glm::abs(hit.uv - texel.uv) * glm::vec2(width, height);
                    if (hit.hit != texel.hit || std::max(apart.x, apart.y) > 0.05f || std::abs(hit.penetration - texel.penetration) > 1e-3f)
                    {
                        ++differences;
                    }
                }
            }
            const double mean = static_cast<double>(iterations) / rays;
            const double texelMean = static_cast<double>(texelIterations) / rays;
            MESSAGE(width, "x", height, ": ", rays, " rays, ", hits, " hits, ", differences, " differences; iterations per ray ", mean,
                    " (texel by texel ", texelMean, ")");
            REQUIRE(rays > 1000);
            CHECK(hits > rays / 10);
            CHECK(differences == 0);
            CHECK(mean < 0.5 * texelMean);
        }
    }
}

TEST_SUITE("renderer/ssr")
{
    TEST_CASE("SSR guide rays: spacing, start and misses given by the four rays around a pixel")
    {
        CHECK(rd::ssrGuideSpacing(0) == 1);
        CHECK(rd::ssrGuideSpacing(1) == 1);
        CHECK(rd::ssrGuideSpacing(2) == 2);
        CHECK(rd::ssrGuideSpacing(3) == 2);
        CHECK(rd::ssrGuideSpacing(4) == 4);
        CHECK(rd::ssrGuideSpacing(100) == 8);
        rd::SsrRay ray; // 100 pixels vers le haut, dans une image de 200 × 200
        ray.s0 = {0.5f, 0.9f};
        ray.s1 = {0.5f, 0.4f};
        ray.tMax = 1.0f;
        ray.valid = true;
        const glm::vec2 size(200.0f);
        const auto start = [&](const std::array<glm::vec2, 4> &guides) { return rd::ssrGuidedStart(ray, guides, size, 2); };
        const glm::vec2 miss(rd::kSsrGuideMiss);
        const glm::vec2 none(rd::kSsrGuideNone);
        // D'accord : un pixel avant le plus proche des quatre (y = 0,51, à 78 pixels).
        const rd::SsrGuidedStart agreed = start({glm::vec2(0.5f, 0.5f), {0.505f, 0.5f}, {0.5f, 0.51f}, {0.505f, 0.51f}});
        CHECK_FALSE(agreed.missed);
        CHECK(agreed.t == doctest::Approx(0.77f));
        CHECK(start({miss, miss, miss, miss}).missed);
        // Pas d'accord : départ au pixel (0).
        for (const auto &guides : {std::array{glm::vec2(0.5f, 0.5f), glm::vec2(0.5f, 0.5f), glm::vec2(0.5f, 0.5f), miss},
                                   std::array{miss, miss, miss, none}, std::array{none, none, none, none},
                                   std::array{glm::vec2(0.5f, 0.5f), glm::vec2(0.5f, 0.5f), glm::vec2(0.5f, 0.5f), glm::vec2(0.5f, 0.6f)}})
        {
            CHECK_FALSE(start(guides).missed);
            CHECK(start(guides).t == 0.0f);
        }
        CHECK(start({glm::vec2(0.5f, 0.9f), {0.5f, 0.9f}, {0.5f, 0.9f}, {0.5f, 0.9f}}).t ==
              doctest::Approx(0.01f)); // jamais avant le premier pixel
    }

    TEST_CASE("SSR guide rays: starting next to the guides' hits gives the hit of the whole march, in fewer iterations")
    {
        constexpr std::uint32_t kWidth = 320;
        constexpr std::uint32_t kHeight = 240;
        constexpr float kThickness = 0.1f;
        const OccluderScene scene(kWidth, kHeight);
        const std::vector<rd::SsrDepthImage> nearest = rd::ssrBuildPyramid(scene.depth);
        const std::vector<rd::SsrDepthImage> farthest = rd::ssrBuildFarthestPyramid(scene.depth);
        const auto march = [&](const rd::SsrRay &ray, float start)
        { return rd::ssrTraceHiZ(ray, nearest, farthest, 64, kThickness, start); };
        for (const std::uint32_t spacing : {2u, 4u})
        {
            CAPTURE(spacing);
            const std::uint32_t columns = (kWidth + spacing - 1) / spacing;
            const std::uint32_t rows = (kHeight + spacing - 1) / spacing;
            std::vector<glm::vec2> guides(std::size_t{columns} * rows, glm::vec2(rd::kSsrGuideNone));
            std::uint64_t guideIterations = 0;
            for (std::uint32_t y = 0; y < rows; ++y)
            {
                for (std::uint32_t x = 0; x < columns; ++x)
                {
                    const rd::SsrRay ray = scene.floorRay(x * spacing, y * spacing);
                    if (ray.valid)
                    {
                        const rd::SsrHit hit = march(ray, 0.0f);
                        guides[std::size_t{y} * columns + x] = hit.hit ? hit.uv : glm::vec2(rd::kSsrGuideMiss);
                        guideIterations += hit.iterations;
                    }
                }
            }
            int rays = 0;
            int differences = 0;
            std::uint64_t whole = 0;
            std::uint64_t guided = guideIterations;
            for (std::uint32_t y = 0; y < kHeight; ++y)
            {
                for (std::uint32_t x = 0; x < kWidth; ++x)
                {
                    const rd::SsrRay ray = scene.floorRay(x, y);
                    if (!ray.valid)
                    {
                        continue;
                    }
                    const auto guide = [&](std::uint32_t i, std::uint32_t j)
                    { return guides[std::size_t{std::min(y / spacing + j, rows - 1)} * columns + std::min(x / spacing + i, columns - 1)]; };
                    const rd::SsrGuidedStart start =
                        rd::ssrGuidedStart(ray, {guide(0, 0), guide(1, 0), guide(0, 1), guide(1, 1)}, {kWidth, kHeight}, spacing);
                    const rd::SsrHit reference = march(ray, 0.0f);
                    const rd::SsrHit hit = start.missed ? rd::SsrHit{} : march(ray, start.t);
                    ++rays;
                    whole += reference.iterations;
                    guided += hit.iterations;
                    const glm::vec2 apart = glm::abs(hit.uv - reference.uv) * glm::vec2(kWidth, kHeight);
                    differences += hit.hit != reference.hit || std::max(apart.x, apart.y) > 0.05f ? 1 : 0;
                }
            }
            MESSAGE("spacing ", spacing, ": ", rays, " rays, ", differences, " differences; iterations ", guided,
                    " (guides included) instead of ", whole);
            REQUIRE(rays > 1000);
            CHECK(differences == 0);
            CHECK(guided * 10 < whole * 7);
        }
    }
}

TEST_SUITE("renderer/ssr/gpu")
{
    TEST_CASE("SSR on a mirror floor: the red cube appears in the floor with SSR (linear and Hi-Z) and not without; registered but "
              "disabled, the image is unchanged")
    {
        FOR_EACH_BACKEND(backend)
        {
            SsrScene scene(backend);
            REQUIRE(scene.gpu.device);
            const glm::vec3 cubeCenter(0.0f, 0.6f, 0.0f);
            auto cube = makeMesh(scene, box(cubeCenter, glm::vec3(0.5f), {1.0f, 0.0f, 0.0f}, "ssr.cube"));
            auto floor = makeMesh(scene, floorQuad({0.2f, 0.2f, 0.2f}));
            floor->setSurface(0.0f, 1.0f); // miroir (mesh.frag : AOV matériau seulement)
            const auto [px, py] = scene.reflectionPixel(cubeCenter);
            INFO("reflection pixel ", px, " ", py);
            REQUIRE(px >= 0);
            REQUIRE(px < static_cast<int>(kSize));
            REQUIRE(py >= 0);
            REQUIRE(py < static_cast<int>(kSize));

            const auto without = rgba(scene.gpu.pixel(scene.render(floor.get(), nullptr, *cube), px, py));
            const auto far = rgba(scene.gpu.pixel(scene.render(floor.get(), nullptr, *cube), 2, kSize - 3));
            INFO("without SSR: ", int(without[0]), " ", int(without[1]), " ", int(without[2]));
            CHECK(without[0] < 80); // le sol gris foncé

            for (const bool hiZ : {false, true})
            {
                CAPTURE(hiZ);
                scene.renderer->removeFeature(rd::SsrFeature::kName);
                scene.addSsr(hiZ);
                const TextureHandle out = scene.render(floor.get(), nullptr, *cube);
                const auto with = rgba(scene.gpu.pixel(out, px, py));
                INFO("with SSR (", rd::toString(scene.ssr->lastTrace()), "): ", int(with[0]), " ", int(with[1]), " ", int(with[2]));
                CHECK((scene.ssr->lastTrace() ==
                       (hiZ && scene.gpu.device->capabilities().compute ? rd::SsrTrace::kHiZ : rd::SsrTrace::kLinear)));
                CHECK(with[0] > without[0] + 60); // le rouge du cube
                CHECK(with[1] <= without[1] + 8);
                CHECK(with[2] <= without[2] + 8);
                // Loin du cube (coin bas gauche), le reflet ne trouve que le vide : rien ne change.
                const auto corner = rgba(scene.gpu.pixel(out, 2, kSize - 3));
                CHECK(std::abs(int(corner[0]) - int(far[0])) <= 2);

                scene.ssr->setEnabled(false); // enregistré, éteint : même image que sans l'effet
                const auto off = rgba(scene.gpu.pixel(scene.render(floor.get(), nullptr, *cube), px, py));
                CHECK(std::abs(int(off[0]) - int(without[0])) <= 1);
                CHECK(std::abs(int(off[1]) - int(without[1])) <= 1);
                CHECK(std::abs(int(off[2]) - int(without[2])) <= 1);
            }

            // Sol rugueux (défaut de mesh.frag, 0,5) : aucune réflexion.
            floor->clearSurface();
            scene.ssr->setEnabled(true);
            const auto rough = rgba(scene.gpu.pixel(scene.render(floor.get(), nullptr, *cube), px, py));
            CHECK(std::abs(int(rough[0]) - int(without[0])) <= 1);
            CHECK(scene.gpu.device->validationErrorCount() == 0);
        }
    }

    TEST_CASE("G1410 SSR asks the scene pass for two targets, normals and reflectance, and makes the scene depth readable by itself")
    {
        FOR_EACH_BACKEND(backend)
        {
            SsrScene scene(backend);
            REQUIRE(scene.gpu.device);
            CHECK(scene.renderer->activeAovs().empty());
            scene.addSsr(true);
            CHECK((scene.renderer->activeAovs() == rd::AovSet{rd::Aov::kNormals, rd::Aov::kReflectance}));
            CHECK_FALSE(scene.renderer->depthAsTextureEnabled()); // pas demandée par l'application : c'est l'effet qui la lit
            auto floor = makeMesh(scene, floorQuad(glm::vec3(1.0f)));
            floor->setSurface(0.0f, 1.0f);
            auto cube = makeMesh(scene, box({0.0f, 0.5f, 0.0f}, glm::vec3(0.5f), {1, 0, 0}, "ssr.cube"));
            scene.render(floor.get(), nullptr, *cube);
            CHECK(scene.renderer->sceneTarget().info().depthSampled);
            CHECK(scene.renderer->sceneTarget().info().colorFormats.size() == 3);
            // Un autre lecteur garde les AOV d'avant : ils s'ajoutent, l'effet ne les remplace pas.
            REQUIRE(scene.renderer->declareAov(rd::Aov::kMaterial).has_value());
            REQUIRE(scene.renderer->declareAov(rd::Aov::kLinearDepth).has_value());
            scene.render(floor.get(), nullptr, *cube);
            CHECK(scene.renderer->sceneTarget().info().colorFormats.size() == 5);
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("SSR with IBL: what leaves the screen keeps the environment's reflection; the cube replaces it where it is found")
    {
        FOR_EACH_BACKEND(backend)
        {
            SsrScene scene(backend);
            REQUIRE(scene.gpu.device);
            if (!scene.gpu.device->capabilities().compute)
            {
                MESSAGE("no compute: no IBL");
                continue;
            }
            scene.addIbl({0.0f, 0.0f, 0.6f}); // ciel bleu uniforme
            scene.addSsr(true);
            scene.ssr->setEnabled(false); // enregistré d'abord : le modèle est fait avec les AOV qu'il lit
            as::RenderModel floor = scene.pbrFloor();
            const glm::vec3 cubeCenter(0.0f, 0.6f, 0.0f);
            auto cube = makeMesh(scene, box(cubeCenter, glm::vec3(0.5f), {1.0f, 0.0f, 0.0f}, "ssr.cube"));
            const auto [px, py] = scene.reflectionPixel(cubeCenter);
            const int ex = 2;
            const int ey = static_cast<int>(kSize) - 3; // sol loin du cube : le rayon sort par le haut de l'écran

            const TextureHandle before = scene.render(nullptr, &floor, *cube);
            const auto cubeBefore = rgba(scene.gpu.pixel(before, px, py));
            const auto edgeBefore = rgba(scene.gpu.pixel(before, ex, ey));
            INFO("without SSR: reflection pixel ", int(cubeBefore[0]), " ", int(cubeBefore[1]), " ", int(cubeBefore[2]), "; edge ",
                 int(edgeBefore[0]), " ", int(edgeBefore[1]), " ", int(edgeBefore[2]));
            CHECK(cubeBefore[2] > 100); // le miroir montre l'environnement bleu (IBL du matériau)
            CHECK(edgeBefore[2] > 100);

            scene.ssr->setEnabled(true);
            const TextureHandle after = scene.render(nullptr, &floor, *cube);
            CHECK(scene.ssr->usedEnvironment());
            const auto cubeAfter = rgba(scene.gpu.pixel(after, px, py));
            const auto edgeAfter = rgba(scene.gpu.pixel(after, ex, ey));
            INFO("with SSR: reflection pixel ", int(cubeAfter[0]), " ", int(cubeAfter[1]), " ", int(cubeAfter[2]), "; edge ",
                 int(edgeAfter[0]), " ", int(edgeAfter[1]), " ", int(edgeAfter[2]));
            CHECK(cubeAfter[0] > cubeBefore[0] + 60); // le cube remplace le ciel
            CHECK(cubeAfter[2] + 60 < cubeBefore[2]);
            // Rayon sorti de l'écran : l'IBL reste, au pixel près.
            CHECK(std::abs(int(edgeAfter[0]) - int(edgeBefore[0])) <= 2);
            CHECK(std::abs(int(edgeAfter[1]) - int(edgeBefore[1])) <= 2);
            CHECK(std::abs(int(edgeAfter[2]) - int(edgeBefore[2])) <= 2);
            CHECK(scene.gpu.device->validationErrorCount() == 0);
        }
    }

    TEST_CASE("SSR Hi-Z and linear give the same picture on an odd-sized target, in perspective and in orthographic: no reflective tile is "
              "missed, no cell of the pyramid is wrong")
    {
        FOR_EACH_BACKEND(backend)
        {
            SsrScene scene(backend);
            REQUIRE(scene.gpu.device);
            if (!scene.gpu.device->capabilities().compute)
            {
                MESSAGE("no compute: no Hi-Z");
                continue;
            }
            constexpr std::uint32_t kWidth = 203; // ni l'un ni l'autre multiple de 16 (carrés réfléchissants) ou de 256 (pyramide)
            constexpr std::uint32_t kHeight = 149;
            scene.renderer->setOutputResolution(kWidth, kHeight);
            scene.camera.setAspect(kWidth, kHeight);
            auto cube = makeMesh(scene, box({0.0f, 0.6f, 0.0f}, glm::vec3(0.5f), {1.0f, 0.0f, 0.0f}, "ssr.cube"));
            auto floor = makeMesh(scene, floorQuad({0.2f, 0.2f, 0.2f}));
            floor->setSurface(0.0f, 1.0f);
            const auto picture = [&](std::optional<bool> hiZ, std::uint32_t guideSpacing = 1)
            {
                scene.renderer->removeFeature(rd::SsrFeature::kName);
                if (hiZ)
                {
                    scene.addSsr(*hiZ);
                    scene.ssr->settings().steps = 256; // la marche linéaire avance alors d'un pixel à la fois
                    scene.ssr->settings().thickness = 0.2f;
                    scene.ssr->settings().guideSpacing = guideSpacing;
                }
                const TextureHandle out = scene.gpu.target(Format::kRGBA8Unorm, {kWidth, kHeight}, "ssr.odd");
                scene.gpu.run(
                    [&](CommandEncoder &e)
                    {
                        REQUIRE(scene.renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                        REQUIRE(scene.renderer->setCamera(scene.camera).has_value());
                        REQUIRE(scene.renderer->drawMesh(*floor).has_value());
                        REQUIRE(scene.renderer->drawMesh(*cube).has_value());
                        REQUIRE(scene.renderer->endFrame({out, Format::kRGBA8Unorm, {kWidth, kHeight}}).has_value());
                    });
                auto bytes = scene.gpu.device->readTexture(out);
                REQUIRE(bytes.has_value());
                REQUIRE(bytes->size() == std::size_t{kWidth} * kHeight * 4);
                return std::move(*bytes);
            };
            const auto differing = [](const std::vector<std::byte> &a, const std::vector<std::byte> &b)
            {
                int count = 0;
                for (std::size_t i = 0; i < a.size(); i += 4)
                {
                    int most = 0;
                    for (std::size_t c = 0; c < 3; ++c)
                    {
                        most = std::max(most, std::abs(std::to_integer<int>(a[i + c]) - std::to_integer<int>(b[i + c])));
                    }
                    count += most > 8 ? 1 : 0;
                }
                return count;
            };
            for (const bool orthographic : {false, true})
            {
                CAPTURE(orthographic);
                if (orthographic)
                {
                    scene.camera.setOrthographic(4.0f);
                }
                const std::vector<std::byte> without = picture(std::nullopt);
                const std::vector<std::byte> linear = picture(false);
                const int reflected = differing(without, linear);
                CHECK(reflected > 1000);
                for (const std::uint32_t spacing : {1u, 2u, 4u}) // sans rayon guide, puis un tous les deux et quatre pixels
                {
                    CAPTURE(spacing);
                    const std::vector<std::byte> hiZ = picture(true, spacing);
                    CHECK((scene.ssr->lastTrace() == rd::SsrTrace::kHiZ));
                    const int different = differing(linear, hiZ);
                    MESSAGE(std::string(tests::backendName(backend)), std::string(orthographic ? " orthographic: " : " perspective: "),
                            reflected, " pixels reflect the cube, ", different, " differ between the linear march and Hi-Z, guide spacing ",
                            spacing);
                    CHECK(different <= reflected / 50); // les bords du reflet, trouvés à une fraction de pixel près par la dichotomie
                }
            }
            CHECK(scene.gpu.device->validationErrorCount() == 0);
        }
    }

    TEST_CASE("G1372 SSR keeps the graph from one frame to the next ; each setting declares the passes again, once")
    {
        FOR_EACH_BACKEND(backend)
        {
            SsrScene scene(backend);
            REQUIRE(scene.gpu.device);
            scene.addSsr(true);
            auto floor = makeMesh(scene, floorQuad({0.2f, 0.2f, 0.2f}));
            floor->setSurface(0.0f, 1.0f);
            const TextureHandle out = scene.gpu.target(Format::kRGBA8Unorm, {128, 128}, "ssr.graph");
            const auto frames = [&](int count)
            {
                for (int i = 0; i < count; ++i)
                {
                    scene.gpu.run(
                        [&](CommandEncoder &e)
                        {
                            REQUIRE(scene.renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                            REQUIRE(scene.renderer->setCamera(scene.camera).has_value());
                            REQUIRE(scene.renderer->drawMesh(*floor).has_value());
                            REQUIRE(scene.renderer->endFrame({out, Format::kRGBA8Unorm, {128, 128}}).has_value());
                        });
                }
                return scene.renderer->graphBuildCount();
            };
            std::uint64_t builds = frames(4);
            CHECK(frames(6) == builds);
            rd::SsrSettings &s = scene.ssr->settings();
            const std::pair<const char *, std::function<void()>> changes[] = {{"steps", [&] { s.steps = 48; }},
                                                                              {"intensity", [&] { s.intensity = 0.5f; }},
                                                                              {"maxRoughness", [&] { s.maxRoughness = 0.6f; }},
                                                                              {"roughnessFadeStart", [&] { s.roughnessFadeStart = 0.2f; }},
                                                                              {"maxDistance", [&] { s.maxDistance = 20.0f; }},
                                                                              {"thickness", [&] { s.thickness = 0.3f; }},
                                                                              {"edgeFade", [&] { s.edgeFade = 0.2f; }},
                                                                              {"guideSpacing", [&] { s.guideSpacing = 4; }},
                                                                              {"preferHiZ", [&] { s.preferHiZ = false; }}};
            for (const auto &[name, change] : changes)
            {
                CAPTURE(name);
                change();
                CHECK(frames(3) == ++builds);
            }
            CHECK(scene.gpu.device->validationErrorCount() == 0);
        }
    }

    TEST_CASE("SSR GPU cost: per-pass time of the trace (linear and Hi-Z) at 1280x720, measured with the GPU timers")
    {
        FOR_EACH_BACKEND(backend)
        {
            SsrScene scene(backend);
            REQUIRE(scene.gpu.device);
            if (!scene.gpu.device->capabilities().timestampQueries)
            {
                MESSAGE("no timestamp queries: cost not measured");
                continue;
            }
            constexpr std::uint32_t kWidth = 1280;
            constexpr std::uint32_t kHeight = 720;
            scene.renderer->setOutputResolution(kWidth, kHeight);
            scene.camera.setAspect(kWidth, kHeight);
            const glm::vec3 cubeCenter(0.0f, 0.6f, 0.0f);
            auto cube = makeMesh(scene, box(cubeCenter, glm::vec3(0.5f), {1.0f, 0.0f, 0.0f}, "ssr.cube"));
            auto floor = makeMesh(scene, floorQuad({0.2f, 0.2f, 0.2f}));
            floor->setSurface(0.0f, 1.0f);
            rd::ProfilerGpuTimerFactory timers(*scene.gpu.device);
            core::Profiler::SetGpuTimerFactory(&timers);
            // Profileur rendu à son état d'origine même si un REQUIRE interrompt le cas : détruit avant `timers` (déclaré après).
            struct GpuTimerReset
            {
                GpuTimerReset() = default;
                GpuTimerReset(const GpuTimerReset &) = delete;
                GpuTimerReset &operator=(const GpuTimerReset &) = delete;
                ~GpuTimerReset()
                {
                    core::Profiler::ClearGpuQueries();
                    core::Profiler::SetGpuTimerFactory(nullptr);
                }
            };
            const GpuTimerReset timersReset;
            for (const bool hiZ : {false, true})
            {
                scene.renderer->removeFeature(rd::SsrFeature::kName);
                scene.addSsr(hiZ);
                const std::string prefix = scene.renderer->renderGraph().profilePrefix(); // « RenderGraph/ »
                const TextureHandle out = scene.gpu.target(Format::kRGBA8Unorm, {kWidth, kHeight}, "ssr.cost");
                for (int i = 0; i < 6; ++i)
                {
                    scene.gpu.run(
                        [&](CommandEncoder &e)
                        {
                            timers.setEncoder(&e);
                            REQUIRE(scene.renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                            REQUIRE(scene.renderer->setCamera(scene.camera).has_value());
                            REQUIRE(scene.renderer->drawMesh(*floor).has_value());
                            REQUIRE(scene.renderer->drawMesh(*cube).has_value());
                            REQUIRE(scene.renderer->endFrame({out, Format::kRGBA8Unorm, {kWidth, kHeight}}).has_value());
                            timers.setEncoder(nullptr);
                        });
                    scene.gpu.device->waitIdle(); // Vulkan : la soumission n'attend pas, la mesure viendrait des images plus tard
                    core::Profiler::Process();
                }
                const auto trace = core::Profiler::GetLastTime(prefix + "post.ssr.trace");
                const auto pyramid = core::Profiler::GetLastTime(prefix + "post.ssr.hiz");
                const auto composite = core::Profiler::GetLastTime(prefix + "post.ssr.composite");
                const auto sceneTime = core::Profiler::GetLastTime(prefix + "scene");
                MESSAGE(std::string(tests::backendName(backend)), " ", std::string(rd::toString(scene.ssr->lastTrace())),
                        " 1280x720: trace ", std::chrono::duration<double, std::milli>(trace).count(), " ms, pyramid ",
                        std::chrono::duration<double, std::milli>(pyramid).count(), " ms, composite ",
                        std::chrono::duration<double, std::milli>(composite).count(), " ms (scene pass ",
                        std::chrono::duration<double, std::milli>(sceneTime).count(), " ms)");
                CHECK(trace.count() > 0);
            }
            CHECK(scene.gpu.device->validationErrorCount() == 0);
        }
    }
}
