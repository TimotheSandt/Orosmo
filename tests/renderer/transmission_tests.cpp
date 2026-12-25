// M10 bis L9 (REN-12c, REN-38) : transmission (KHR_materials_transmission), volume (KHR_materials_volume) et ior
// (KHR_materials_ior) par réfraction en espace écran : copie de la scène opaque avec mips (passe « transmission.copy » de
// SceneRenderer), lecture décalée selon la normale, l'ior et l'épaisseur, flou selon la rugosité (niveau de mip), Beer-Lambert.
// Références CPU des formules (transmission.hpp) et mêmes fonctions sur le GPU (compute) ; plaque de verre dessinée devant un fond
// sans éclairage, comparée pixel à pixel à la référence CPU appliquée à l'image opaque ; transmission 0 et absence de matériau
// transmissif : image et passes d'avant ; glTF écrit à la main ; OIT des matériaux PBR mélangés (G1101) ; coût indicatif.
// M10 bis L20 (A153 point 4) : le renderer confie ces matériaux au premier « receveur de transparents »
// (`RenderFeature::receivesTransparents`), plus à une `TransparentFeature` trouvée par `dynamic_cast`.
// Suites `renderer/transmission` (sans GPU) et `renderer/transmission/gpu`.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/gpu_fixture.hpp"
#include "support/result_support.hpp"
#include "support/temp_dir.hpp"

#include <orosmo/assets/model.hpp>
#include <orosmo/assets/render_model.hpp>
#include <orosmo/assets/texture_cache.hpp>
#include <orosmo/core/log.hpp>
#include <orosmo/renderer/area_light.hpp>
#include <orosmo/renderer/camera.hpp>
#include <orosmo/renderer/gpu_timer.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/material.hpp>
#include <orosmo/renderer/mesh.hpp>
#include <orosmo/renderer/mesh_builder.hpp>
#include <orosmo/renderer/pipeline_cache.hpp>
#include <orosmo/renderer/scene_renderer.hpp>
#include <orosmo/renderer/shader_library.hpp>
#include <orosmo/renderer/transmission.hpp>
#include <orosmo/renderer/transparent_feature.hpp>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
namespace rd = orosmo::renderer;
namespace as = orosmo::assets;

namespace
{

fs::path shaderDir() { return tests::repoRoot(__FILE__) / "shaders" / "rhi"; }
fs::path includeRoot() { return tests::repoRoot(__FILE__) / "shaders" / "include"; }

bool contains(const std::vector<std::string> &names, const std::string &name) { return std::ranges::find(names, name) != names.end(); }
std::ptrdiff_t indexOf(const std::vector<std::string> &names, const std::string &name)
{
    const auto it = std::ranges::find(names, name);
    return it == names.end() ? -1 : it - names.begin();
}

std::size_t warningsContaining(const std::string &text)
{
    std::size_t count = 0;
    for (const auto &r : orosmo::core::Logger::RecordsSince(0))
        if (r.level == orosmo::core::LogLevel::L_WARNING && r.message.find(text) != std::string::npos)
            count += r.repetition;
    return count;
}

// ── Scène de test : fond sans éclairage et plaque PBR, sans lumière ni ambiante, sortie RGBA8 linéaire ───────────────────────
struct GlassScene
{
    Gpu gpu;
    std::uint32_t size;
    std::unique_ptr<rd::ShaderLibrary> library;
    std::unique_ptr<rd::PipelineCache> pipelines;
    std::unique_ptr<rd::SceneRenderer> renderer;
    std::shared_ptr<rd::PbrDefaults> defaults;
    std::optional<rd::LightManager> lights;
    rd::TransparentFeature *transparents = nullptr;
    rd::Camera camera;

    GlassScene(Backend backend, std::uint32_t side, bool withTransparents = false) : gpu(backend, {side, side}), size(side)
    {
        if (!gpu.device)
            return;
        library = std::make_unique<rd::ShaderLibrary>(*gpu.device);
        pipelines = std::make_unique<rd::PipelineCache>(*gpu.device);
        renderer = tests::valueOf(rd::SceneRenderer::create(*gpu.device, *library, *pipelines, {.shaderDirectory = shaderDir()}));
        renderer->setOutputResolution(static_cast<int>(side), static_cast<int>(side));
        defaults = tests::valueOf(rd::PbrDefaults::create(*gpu.device));
        lights.emplace(tests::valueOf(rd::LightManager::create(*gpu.device)));
        lights->setAmbientLight({1, 1, 1}, 0.0f);
        renderer->setLights(&*lights);
        if (withTransparents)
        {
            auto feature = tests::valueOf(rd::TransparentFeature::create(*gpu.device, *library, *pipelines, shaderDir()));
            transparents = static_cast<rd::TransparentFeature *>(tests::valueOf(renderer->addFeature(std::move(feature))));
        }
        camera.setAspect(side, side);
        camera.setFovDegrees(40.0f);
        camera.setNearPlane(0.1f);
        camera.setFarPlane(100.0f);
        camera.setPosition({0.0f, 0.0f, 0.0f});
        camera.setForward({0.0f, 0.0f, -1.0f});
    }
    ~GlassScene() { renderer.reset(); }

    std::shared_ptr<rd::PbrMaterial> material(rd::PbrMaterialDesc desc)
    {
        return tests::valueOf(rd::PbrMaterial::create(*gpu.device, std::move(desc), defaults));
    }

    std::vector<std::uint8_t> render(std::initializer_list<rd::Mesh *> meshes, rd::GpuTimer *timer = nullptr)
    {
        return renderWith(
            [&]
            {
                for (rd::Mesh *m : meshes)
                {
                    auto drawn = renderer->drawMesh(*m);
                    INFO((drawn ? std::string() : drawn.error().message));
                    REQUIRE(drawn.has_value());
                }
            },
            timer);
    }
    std::vector<std::uint8_t> renderWith(const std::function<void()> &draw, rd::GpuTimer *timer = nullptr)
    {
        REQUIRE(lights->upload().has_value());
        const TextureHandle out = gpu.target(Format::kRGBA8Unorm, {size, size}, "output");
        gpu.run(
            [&](CommandEncoder &e)
            {
                if (timer != nullptr)
                {
                    timer->reset();
                    timer->begin(e);
                }
                REQUIRE(renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                REQUIRE(renderer->setCamera(camera).has_value());
                draw();
                auto ended = renderer->endFrame({out, Format::kRGBA8Unorm, {size, size}});
                INFO((ended ? std::string() : ended.error().message));
                REQUIRE(ended.has_value());
                if (timer != nullptr)
                    timer->end(e);
            });
        TextureCopy c;
        c.size = {size, size, 1};
        auto data = gpu->readTexture(out, c);
        REQUIRE(data.has_value());
        std::vector<std::uint8_t> px(data->size());
        std::memcpy(px.data(), data->data(), data->size());
        (void)gpu->destroy(out);
        return px;
    }
};

std::shared_ptr<rd::Texture> texture(Device &device, std::uint32_t width, std::uint32_t height, const std::vector<std::uint8_t> &rgba,
                                     rd::FilterMode filter = rd::FilterMode::kNearest)
{
    rd::TextureInfo info;
    info.format = Format::kRGBA8Unorm;
    info.width = width;
    info.height = height;
    info.filter = filter;
    info.address = AddressMode::kClampToEdge;
    info.debugName = "transmission.test";
    std::vector<std::byte> px(rgba.size());
    std::memcpy(px.data(), rgba.data(), rgba.size());
    return std::make_shared<rd::Texture>(tests::valueOf(rd::Texture::create(device, info, px)));
}

// Fond : plan 20 × 20 à z = -10 face à la caméra, sans éclairage (KHR_materials_unlit), moitié gauche orange, moitié droite bleue.
rd::Mesh background(GlassScene &s)
{
    rd::MeshBuilder builder(rd::MeshLayout::kPbr);
    builder.addPlane({20.0f, 20.0f});
    rd::Mesh mesh = tests::valueOf(builder.create(*s.gpu.device));
    rd::PbrMaterialDesc d;
    d.name = "background";
    d.unlit = true;
    d.maps[std::size_t(rd::PbrMap::kBaseColor)] = texture(*s.gpu.device, 2, 1, {230, 140, 40, 255, 40, 90, 220, 255});
    mesh.setMaterial(s.material(d));
    mesh.setModelMatrix(glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, -10)) *
                        glm::rotate(glm::mat4(1.0f), glm::radians(90.0f), glm::vec3(1, 0, 0)));
    return mesh;
}

// Plaque de verre : plan 2 × 2 à z = -4, tournée de 35° autour de Y (normale (sin 35°, 0, cos 35°)).
constexpr float kGlassTurn = 35.0f;
glm::mat4 glassMatrix()
{
    return glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, -4)) *
           glm::rotate(glm::mat4(1.0f), glm::radians(kGlassTurn), glm::vec3(0, 1, 0)) *
           glm::rotate(glm::mat4(1.0f), glm::radians(90.0f), glm::vec3(1, 0, 0));
}

rd::PbrMaterialDesc glassDesc(float thickness, float roughness, glm::vec3 tint, float distance)
{
    rd::PbrMaterialDesc d;
    d.name = "glass";
    d.params.baseColorFactor = glm::vec4(1.0f);
    d.params.metallic = 0.0f;
    d.params.roughness = roughness;
    d.transmission = true;
    d.params.transmission = 1.0f;
    d.params.ior = 1.5f;
    d.params.thickness = thickness;
    d.params.attenuationColor = tint;
    d.params.attenuationDistance = distance;
    return d;
}

// Rayon de la caméra (origine, regard -Z) par le centre du pixel (x, y) ; ligne 0 en haut (A26 : NDC y = +1 en haut).
glm::dvec3 rayThrough(const rd::Camera &camera, std::uint32_t size, std::uint32_t x, std::uint32_t y)
{
    const glm::dmat4 inv = glm::inverse(glm::dmat4(camera.projectionMatrix() * camera.viewMatrix()));
    const double nx = (x + 0.5) / size * 2.0 - 1.0, ny = 1.0 - (y + 0.5) / size * 2.0;
    glm::dvec4 a = inv * glm::dvec4(nx, ny, 1.0, 1.0); // reverse-Z : plan proche en 1
    glm::dvec4 b = inv * glm::dvec4(nx, ny, 0.5, 1.0);
    return glm::normalize(glm::dvec3(b) / b.w - glm::dvec3(a) / a.w);
}

glm::dvec3 pixel(const std::vector<std::uint8_t> &px, std::uint32_t size, int x, int y)
{
    const std::size_t i = (std::size_t(y) * size + std::size_t(x)) * 4;
    return glm::dvec3(px[i], px[i + 1], px[i + 2]) / 255.0;
}

// Vrai si les texels de `px` autour de (x, y) (rayon `r`) ont tous la même couleur (à 1/255 près).
bool uniformAround(const std::vector<std::uint8_t> &px, std::uint32_t size, int x, int y, int r)
{
    if (x - r < 0 || y - r < 0 || x + r >= int(size) || y + r >= int(size))
        return false;
    const glm::dvec3 c = pixel(px, size, x, y);
    for (int dy = -r; dy <= r; ++dy)
        for (int dx = -r; dx <= r; ++dx)
        {
            const glm::dvec3 d = glm::abs(pixel(px, size, x + dx, y + dy) - c);
            if (std::max({d.x, d.y, d.z}) > 1.5 / 255.0)
                return false;
        }
    return true;
}

struct Comparison
{
    int compared = 0;
    int shifted = 0; // pixels dont la couleur attendue vient de l'autre moitié du fond (décalage visible)
    double mean = 0.0;
    double worst = 0.0;
};

// Compare la plaque rendue à la référence CPU : lumière derrière = image opaque lue au point de sortie du rayon réfracté (ou sa
// moyenne pour une rugosité 1 : dernier niveau de mip), × atténuation × (1 − réflectance de l'environnement).
Comparison compareGlass(const GlassScene &s, const std::vector<std::uint8_t> &opaque, const std::vector<std::uint8_t> &glass,
                        const rd::PbrMaterialDesc &d)
{
    const glm::dmat4 model = glassMatrix();
    const glm::dmat4 local = glm::inverse(model);
    const glm::dvec3 center(model[3]);
    const glm::dvec3 normal = glm::normalize(glm::dvec3(model * glm::dvec4(0, 1, 0, 0)));
    const glm::dmat4 viewProj = glm::dmat4(s.camera.projectionMatrix() * s.camera.viewMatrix());
    glm::dvec3 mean(0.0);
    for (std::uint32_t y = 0; y < s.size; ++y)
        for (std::uint32_t x = 0; x < s.size; ++x)
            mean += pixel(opaque, s.size, int(x), int(y));
    mean /= double(s.size * s.size);
    const double roughness = std::clamp(double(d.params.roughness), 0.03, 1.0);
    Comparison out;
    double sum = 0.0;
    for (std::uint32_t y = 0; y < s.size; ++y)
        for (std::uint32_t x = 0; x < s.size; ++x)
        {
            const glm::dvec3 dir = rayThrough(s.camera, s.size, x, y);
            const double t = glm::dot(center, normal) / glm::dot(dir, normal);
            const glm::dvec3 hit = dir * t;
            const glm::dvec3 q = glm::dvec3(local * glm::dvec4(hit, 1.0));
            if (t <= 0.0 || std::abs(q.x) > 0.9 || std::abs(q.z) > 0.9)
                continue; // hors de la plaque, ou près de son bord
            const glm::vec3 v = glm::vec3(-dir);
            const glm::vec3 ray = rd::transmissionRay(glm::vec3(normal), v, d.params.thickness, d.params.ior, glm::vec3(1.0f));
            glm::dvec3 behind;
            if (roughness >= 1.0)
                behind = mean;
            else
            {
                const glm::dvec4 clip = viewProj * glm::dvec4(hit + glm::dvec3(ray), 1.0);
                const glm::vec2 uv = rd::transmissionUv(glm::vec4(clip));
                const int tx = int(std::floor(uv.x * s.size)), ty = int(std::floor(uv.y * s.size));
                if (!uniformAround(opaque, s.size, tx, ty, 5))
                    continue; // près de la limite des deux moitiés : les niveaux de mip et le filtre y mélangent
                behind = pixel(opaque, s.size, tx, ty);
                const glm::dvec3 here = pixel(opaque, s.size, int(x), int(y));
                if (glm::length(here - behind) > 0.3)
                    ++out.shifted;
            }
            const glm::dvec3 tint = glm::dvec3(
                rd::volumeAttenuation(glm::vec3(1.0f), glm::length(ray), d.params.attenuationColor, d.params.attenuationDistance));
            const glm::dvec3 reflected = glm::dvec3(
                rd::transmissionEnvBrdf(glm::vec3(0.04f), float(roughness), std::max(float(glm::dot(normal, glm::dvec3(v))), 1e-4f)));
            const glm::dvec3 expected = glm::clamp((1.0 - reflected) * tint * behind, 0.0, 1.0);
            const glm::dvec3 got = pixel(glass, s.size, int(x), int(y));
            for (int k = 0; k < 3; ++k)
            {
                const double e = std::abs(got[k] - expected[k]);
                sum += e;
                out.worst = std::max(out.worst, e);
            }
            ++out.compared;
        }
    out.mean = out.compared > 0 ? sum / (3.0 * out.compared) : 0.0;
    return out;
}

} // namespace

TEST_SUITE("renderer/transmission")
{
    TEST_CASE("M10bis-L9 CPU reference: refraction offset (Snell), mip level from roughness and ior, Beer-Lambert attenuation")
    {
        const auto approx = [](double x) { return doctest::Approx(x).epsilon(1e-5).scale(1.0); };
        const glm::vec3 n(0, 0, 1);
        // Incidence normale : le rayon traverse droit, quel que soit l'ior ; épaisseur 0 (paroi fine) : aucun décalage.
        glm::vec3 r = rd::transmissionRay(n, n, 2.0f, 1.5f, glm::vec3(1.0f));
        CHECK(r.x == approx(0.0));
        CHECK(r.z == approx(-2.0));
        r = rd::transmissionRay(n, glm::normalize(glm::vec3(1, 0, 1)), 0.0f, 1.5f, glm::vec3(1.0f));
        CHECK(glm::length(r) == approx(0.0));
        // 45° : sin θt = sin 45° / 1,5 (loi de Snell), du côté opposé à la vue ; longueur = épaisseur × échelle.
        const glm::vec3 v45 = glm::normalize(glm::vec3(1, 0, 1));
        r = rd::transmissionRay(n, v45, 1.0f, 1.5f, glm::vec3(1.0f));
        CHECK(glm::length(r) == approx(1.0));
        CHECK(-r.x == approx(std::sin(glm::radians(45.0)) / 1.5));
        CHECK(r.z < 0.0f);
        // ior 1 : pas de déviation (le rayon continue dans la direction de la vue).
        r = rd::transmissionRay(n, v45, 1.0f, 1.0f, glm::vec3(1.0f));
        CHECK(r.x == approx(-v45.x));
        CHECK(r.z == approx(-v45.z));
        // Échelle du modèle : composante par composante (comme le Sample Viewer).
        r = rd::transmissionRay(n, n, 1.0f, 1.5f, glm::vec3(1.0f, 1.0f, 3.0f));
        CHECK(r.z == approx(-3.0));
        // Niveau de mip : 0 pour une surface lisse ou un ior 1, log2(largeur) pour une rugosité 1 et un ior ≥ 1,5.
        CHECK(rd::transmissionLod(0.0f, 1.5f, 1024.0f) == approx(0.0));
        CHECK(rd::transmissionLod(1.0f, 1.5f, 1024.0f) == approx(10.0));
        CHECK(rd::transmissionLod(1.0f, 2.4f, 1024.0f) == approx(10.0));
        CHECK(rd::transmissionLod(1.0f, 1.0f, 1024.0f) == approx(0.0));
        CHECK(rd::transmissionLod(0.5f, 1.25f, 256.0f) == approx(8.0 * 0.5 * 0.5));
        CHECK(rd::transmissionRoughness(0.4f, 1.1f) == approx(0.4 * 0.2));
        // Beer-Lambert : couleur après la distance d'atténuation, carré après le double, rien après 0 ; distance 0 = infinie.
        const glm::vec3 c(1.0f, 0.5f, 0.25f), white(1.0f);
        CHECK(rd::volumeAttenuation(white, 1.0f, c, 1.0f).y == approx(0.5));
        CHECK(rd::volumeAttenuation(white, 2.0f, c, 1.0f).z == approx(0.0625));
        CHECK(rd::volumeAttenuation(white, 0.0f, c, 1.0f).z == approx(1.0));
        CHECK(rd::volumeAttenuation(white, 5.0f, c, 0.0f).z == approx(1.0));
        CHECK(rd::volumeAttenuation(glm::vec3(0.8f), 0.5f, c, 0.25f).y == approx(0.8 * 0.25));
        // Normale nulle (interpolation dégénérée) : pas de NaN, le rayon garde la direction de vue.
        const glm::vec3 flatRay = rd::transmissionRay(glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, 1.0f), 0.5f, 1.5f, glm::vec3(1.0f));
        CHECK(flatRay.x == approx(0.0));
        CHECK(flatRay.z == approx(-0.5));
        // Écran : centre du découpage au centre, coin (+1, +1) en haut à droite (ligne 0 en haut).
        glm::vec2 uv = rd::transmissionUv({0.0f, 0.0f, 0.5f, 2.0f});
        CHECK(uv.x == approx(0.5));
        CHECK(uv.y == approx(0.5));
        uv = rd::transmissionUv({2.0f, 2.0f, 0.5f, 2.0f});
        CHECK(uv.x == approx(1.0));
        CHECK(uv.y == approx(0.0));
        // Réflectance de l'environnement (Karis) : environ F0 de face sur une surface lisse, plus forte en rasant, dans [0, 1].
        CHECK(rd::transmissionEnvBrdf(glm::vec3(0.04f), 0.03f, 1.0f).x == doctest::Approx(0.04).epsilon(0.25));
        CHECK(rd::transmissionEnvBrdf(glm::vec3(0.04f), 0.03f, 0.05f).x > 0.3f);
        for (const float rough : {0.03f, 0.3f, 1.0f})
            for (const float nv : {0.01f, 0.5f, 1.0f})
            {
                const float e = rd::transmissionEnvBrdf(glm::vec3(0.04f), rough, nv).x;
                CHECK(e >= 0.0f);
                CHECK(e <= 1.0f);
            }
    }

    TEST_CASE("M10bis-L9 material: variant bits and defines, binding 15 shared by transmission and thickness, texture budget, blend mode")
    {
        using namespace rd;
        CHECK(pbrMapBinding(PbrMap::kTransmission) == 15u);
        CHECK(pbrMapBinding(PbrMap::kThickness) == 15u);
        CHECK(pbrMapBinding(PbrMap::kHeight) == 14u); // L8 inchangé
        CHECK(kTransmissionColorBinding == 12u);
        CHECK(PbrMaterial::kParamsBlockSize == 160u);
        // Sans le drapeau (ou sans éclairage) : aucun bit, même si les réglages sont donnés.
        PbrMaterialDesc plain;
        plain.params.transmission = 1.0f;
        plain.params.thickness = 2.0f;
        CHECK(plain.features() == 0u);
        PbrMaterialDesc unlit;
        unlit.unlit = true;
        unlit.transmission = true;
        CHECK(unlit.features() == kPbrUnlit);
        PbrMaterialDesc glass;
        glass.transmission = true;
        CHECK(glass.features() == kPbrTransmission);
        const std::vector<Define> defines = pbrDefines(kPbrTransmission | kPbrTransmissionMap | kPbrThicknessMap);
        REQUIRE(defines.size() == 3);
        CHECK(defines[0].first == "OROSMO_PBR_TRANSMISSION");
        CHECK(defines[1].first == "OROSMO_PBR_TRANSMISSION_MAP");
        CHECK(defines[2].first == "OROSMO_PBR_THICKNESS_MAP");
        // Budget : la copie de la scène, puis une seule carte pour la transmission et l'épaisseur.
        CHECK(pbrSampledTextureCount(kPbrTransmission) == 6u);
        CHECK(pbrSampledTextureCount(kPbrTransmission | kPbrTransmissionMap | kPbrThicknessMap) == 7u);
        CHECK(pbrSampledTextureCount(kPbrTransmission | kPbrThicknessMap) == 7u);
        CHECK(pbrSampledTextureCount(kPbrTransmissionMap) == 5u); // une carte ne compte qu'avec l'extension
        // Le plus complet : 18 (L8) + 2 = 20, sous la limite des deux GPU de test (32).
        const std::uint32_t all = kPbrClearcoat | kPbrClearcoatMap | kPbrClearcoatRoughnessMap | kPbrClearcoatNormalMap | kPbrSheen |
                                  kPbrSheenColorMap | kPbrSheenRoughnessMap | kPbrParallax | kPbrShadows | kPbrTransmission |
                                  kPbrTransmissionMap;
        CHECK(pbrSampledTextureCount(all, {{"OROSMO_IBL", "1"}, {"OROSMO_GI", "1"}, {"OROSMO_LIGHTMAP", "1"}}) == 20u);
    }
}

TEST_SUITE("renderer/transmission/gpu")
{
    TEST_CASE("M10bis-L9 GLSL transmission functions match their CPU references")
    {
        const char *cs = R"(#version 450
#include "orosmo/transmission.glsl"
layout(local_size_x = 1) in;
layout(set = 0, binding = 1, std430) buffer Out { float o[]; };
void put3(int i, vec3 v) { o[i] = v.x; o[i + 1] = v.y; o[i + 2] = v.z; }
void main()
{
    vec3 n = normalize(vec3(0.2, 0.1, 1.0));
    vec3 v = normalize(vec3(0.6, -0.3, 0.7));
    put3(0, transmissionRay(n, v, 0.8, 1.5, vec3(1.0, 2.0, 0.5)));
    put3(3, transmissionRay(n, v, 0.0, 1.5, vec3(1.0)));
    put3(6, transmissionRay(n, v, 1.0, 1.0, vec3(1.0)));
    o[9] = transmissionLod(0.6, 1.5, 512.0);
    o[10] = transmissionLod(0.6, 1.2, 512.0);
    o[11] = transmissionRoughness(0.3, 1.33);
    vec2 uv = transmissionUv(vec4(0.4, -0.6, 0.5, 2.0));
    o[12] = uv.x; o[13] = uv.y;
    put3(14, volumeAttenuation(vec3(0.9, 0.8, 0.7), 0.7, vec3(0.9, 0.5, 0.2), 0.4));
    put3(17, volumeAttenuation(vec3(0.9, 0.8, 0.7), 3.0, vec3(0.9, 0.5, 0.2), 0.0));
    put3(20, transmissionEnvBrdf(vec3(0.04), 0.2, 0.6));
    put3(23, transmissionEnvBrdf(vec3(0.5, 0.2, 0.04), 0.8, 0.1));
}
)";
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            CompileOptions options;
            options.name = "transmission";
            options.includeResolver = fileIncludeResolver({includeRoot()});
            auto shader = createShaderFromGlsl(*gpu.device, ShaderStage::kCompute, cs, options);
            INFO((shader ? std::string() : shader.error().message));
            REQUIRE(shader.has_value());
            auto pipe = gpu->createComputePipeline({.compute = *shader});
            REQUIRE(pipe.has_value());
            const BufferHandle out = gpu.buffer(BufferUsage::kStorage | BufferUsage::kCopySrc, {}, 32 * 4);
            BindGroupDesc g;
            g.entries = {{.binding = 1, .type = BindingType::kStorageBuffer, .buffer = out}};
            auto group = gpu->createBindGroup(g);
            REQUIRE(group.has_value());
            gpu.run(
                [&](CommandEncoder &e)
                {
                    e.bindComputePipeline(*pipe);
                    e.setBindGroup(0, *group);
                    e.dispatch(1, 1, 1);
                });
            auto data = gpu->readBuffer(out, 0, 32 * 4);
            REQUIRE(data.has_value());
            float o[32];
            std::memcpy(o, data->data(), sizeof o);
            const auto approx = [](double x) { return doctest::Approx(x).epsilon(1e-4).scale(1.0); };
            const glm::vec3 n = glm::normalize(glm::vec3(0.2f, 0.1f, 1.0f)), v = glm::normalize(glm::vec3(0.6f, -0.3f, 0.7f));
            const auto check3 = [&](int i, const glm::vec3 &e)
            {
                CHECK(o[i] == approx(e.x));
                CHECK(o[i + 1] == approx(e.y));
                CHECK(o[i + 2] == approx(e.z));
            };
            check3(0, rd::transmissionRay(n, v, 0.8f, 1.5f, {1.0f, 2.0f, 0.5f}));
            check3(3, rd::transmissionRay(n, v, 0.0f, 1.5f, glm::vec3(1.0f)));
            check3(6, rd::transmissionRay(n, v, 1.0f, 1.0f, glm::vec3(1.0f)));
            CHECK(o[9] == approx(rd::transmissionLod(0.6f, 1.5f, 512.0f)));
            CHECK(o[10] == approx(rd::transmissionLod(0.6f, 1.2f, 512.0f)));
            CHECK(o[11] == approx(rd::transmissionRoughness(0.3f, 1.33f)));
            const glm::vec2 uv = rd::transmissionUv({0.4f, -0.6f, 0.5f, 2.0f});
            CHECK(o[12] == approx(uv.x));
            CHECK(o[13] == approx(uv.y));
            check3(14, rd::volumeAttenuation({0.9f, 0.8f, 0.7f}, 0.7f, {0.9f, 0.5f, 0.2f}, 0.4f));
            check3(17, rd::volumeAttenuation({0.9f, 0.8f, 0.7f}, 3.0f, {0.9f, 0.5f, 0.2f}, 0.0f));
            check3(20, rd::transmissionEnvBrdf(glm::vec3(0.04f), 0.2f, 0.6f));
            check3(23, rd::transmissionEnvBrdf({0.5f, 0.2f, 0.04f}, 0.8f, 0.1f));
            gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE(
        "M10bis-L9 a glass plate shows the opaque scene behind it shifted, tinted and blurred as the CPU reference (OpenGL and Vulkan)")
    {
        constexpr std::uint32_t kSize = 128;
        struct Case
        {
            const char *name;
            rd::PbrMaterialDesc desc;
            bool expectShift;
        };
        const Case cases[] = {
            {"thick, tinted", glassDesc(1.0f, 0.0f, {1.0f, 0.6f, 0.3f}, 1.0f), true},
            {"thin walls", glassDesc(0.0f, 0.0f, {1.0f, 0.6f, 0.3f}, 1.0f), false},
            {"rough (last mip)", glassDesc(0.0f, 1.0f, glm::vec3(1.0f), 0.0f), false},
        };
        FOR_EACH_BACKEND(backend)
        {
            const std::string api(tests::backendName(backend));
            GlassScene s(backend, kSize);
            REQUIRE(s.gpu.device);
            rd::Mesh back = background(s);
            const std::vector<std::uint8_t> opaque = s.render({&back});
            // Sans matériau transmissif : ni passe de copie, ni passe de transmission, aucune texture créée.
            {
                const auto order = s.renderer->renderGraph().executionOrder();
                CHECK_FALSE(contains(order, "transmission.copy"));
                CHECK_FALSE(contains(order, "transmission"));
                CHECK(s.renderer->transmissionDrawCount() == 0);
                CHECK(s.renderer->transmissionColor().isNull());
            }
            rd::MeshBuilder plate(rd::MeshLayout::kPbr);
            plate.addPlane({2.0f, 2.0f});
            for (const Case &c : cases)
            {
                CAPTURE(c.name);
                rd::Mesh glass = tests::valueOf(plate.create(*s.gpu.device));
                const auto material = s.material(c.desc);
                CHECK(material->blend() == rd::BlendMode::kTransmission);
                glass.setMaterial(material);
                glass.setModelMatrix(glassMatrix());
                const std::vector<std::uint8_t> px = s.render({&glass, &back}); // verre déposé d'abord : la passe le joue après la copie
                const auto order = s.renderer->renderGraph().executionOrder();
                CHECK(indexOf(order, "scene") >= 0);
                CHECK(indexOf(order, "scene") < indexOf(order, "transmission.copy"));
                CHECK(indexOf(order, "transmission.copy") < indexOf(order, "transmission"));
                CHECK(s.renderer->transmissionDrawCount() == 1);
                CHECK_FALSE(s.renderer->transmissionColor().isNull());
                const Comparison cmp = compareGlass(s, opaque, px, c.desc);
                MESSAGE(api, " ", std::string(c.name), ": ", cmp.compared, " pixels, mean |GPU - CPU| ", cmp.mean * 255.0, "/255, max ",
                        cmp.worst * 255.0, "/255, ", cmp.shifted, " pixels show the other half of the background (shift)");
                REQUIRE(cmp.compared > 1500);
                CHECK(cmp.mean <= 1.0 / 255.0);
                CHECK(cmp.worst <= 4.0 / 255.0);
                if (c.expectShift)
                    CHECK(cmp.shifted > 100);
                else
                    CHECK(cmp.shifted == 0);
            }
            // De retour sans verre : passes retirées, même image qu'au début (à l'octet).
            CHECK(s.render({&back}) == opaque);
            CHECK_FALSE(contains(s.renderer->renderGraph().executionOrder(), "transmission"));
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("G1340 rectangle read by a transmissive object: projected box, reach, margin, picture bounds")
    {
        rd::Camera camera;
        camera.setAspect(200, 100);
        camera.setFovDegrees(90.0f);
        camera.setNearPlane(0.1f);
        camera.setPosition({0.0f, 0.0f, 0.0f});
        camera.setForward({0.0f, 0.0f, -1.0f});
        const glm::mat4 viewProj = camera.projectionMatrix() * camera.viewMatrix();
        const Extent2D size{200, 100};
        // Demi-hauteur visible à la distance d : d. Boîte de 1 à la distance 5 (face avant à 4,5) : ±0,5 / 4,5 de la demi-hauteur.
        const rd::Aabb box{{-0.5f, -0.5f, -5.5f}, {0.5f, 0.5f, -4.5f}};
        const Rect r = rd::transmissionReadRect(box, 0.0f, viewProj, size, 0);
        const auto half = static_cast<double>(0.5f / 4.5f * 50.0f);
        CHECK(r.x == static_cast<int>(std::floor(100.0 - half)));
        CHECK(r.y == static_cast<int>(std::floor(50.0 - half)));
        CHECK(static_cast<int>(r.width) == static_cast<int>(std::ceil(100.0 + half)) - r.x);
        CHECK(static_cast<int>(r.height) == static_cast<int>(std::ceil(50.0 + half)) - r.y);
        // Portée et marge l'agrandissent de chaque côté.
        const Rect grown = rd::transmissionReadRect(box, 1.0f, viewProj, size, 3);
        CHECK(grown.x < r.x - 3);
        CHECK(grown.width > r.width + 6);
        // Au-dessus à droite : ligne 0 en haut.
        const Rect up = rd::transmissionReadRect({{2.0f, 2.0f, -5.5f}, {3.0f, 3.0f, -4.5f}}, 0.0f, viewProj, size, 0);
        CHECK(up.x > 100);
        CHECK(up.y + static_cast<int>(up.height) < 50);
        // Hors de l'image : un bord au moins, jamais vide ni dehors ; autour de l'œil : toute l'image.
        const Rect outside = rd::transmissionReadRect({{-90.0f, -0.5f, -5.5f}, {-80.0f, 0.5f, -4.5f}}, 0.0f, viewProj, size, 0);
        CHECK(outside.x == 0);
        CHECK(outside.width >= 1);
        const Rect right = rd::transmissionReadRect({{80.0f, -0.5f, -5.5f}, {90.0f, 0.5f, -4.5f}}, 0.0f, viewProj, size, 0);
        CHECK(right.x + static_cast<int>(right.width) <= 200);
        CHECK(right.width >= 1);
        const Rect around = rd::transmissionReadRect({{-1.0f, -1.0f, -1.0f}, {1.0f, 1.0f, 1.0f}}, 0.0f, viewProj, size, 0);
        CHECK((around.x == 0 && around.y == 0 && around.width == 200 && around.height == 100));
        const Rect unknown = rd::transmissionReadRect(rd::Aabb::empty(), 0.0f, viewProj, size, 0);
        CHECK((unknown.width == 200 && unknown.height == 100));
        const Rect both = rd::rectUnion({10, 20, 5, 5}, {30, 10, 10, 4});
        CHECK((both.x == 10 && both.y == 10 && both.width == 30 && both.height == 15));
        CHECK(rd::rectUnion({}, {3, 4, 5, 6}).width == 5);
    }

    TEST_CASE("G1340 only the texels read by smooth static glass are copied: same picture as the whole copy, on odd sizes too")
    {
        FOR_EACH_BACKEND(backend)
        {
            for (const std::uint32_t side : {128u, 131u})
            {
                CAPTURE(side);
                GlassScene s(backend, side);
                REQUIRE(s.gpu.device);
                rd::Mesh back = background(s);
                rd::MeshBuilder plate(rd::MeshLayout::kPbr);
                plate.addPlane({0.8f, 0.8f}); // la boîte est agrandie de l'épaisseur : une plaque plus grande lirait presque toute l'image
                rd::Mesh glass = tests::valueOf(plate.create(*s.gpu.device));
                glass.setMaterial(s.material(glassDesc(0.2f, 0.0f, {1.0f, 0.6f, 0.3f}, 1.0f)));
                glass.setModelMatrix(glassMatrix());
                const auto partial = s.render({&back, &glass});
                const Rect area = s.renderer->transmissionCopyArea();
                MESSAGE(std::string(tests::backendName(backend)), " ", side, ": copied ", area.width, " x ", area.height);
                CHECK(area.width * area.height < side * side * 3 / 4);

                // Sommets réécrits (mêmes valeurs) : boîte plus sûre, copie entière et tous les mips.
                rd::Mesh moved = tests::valueOf(plate.create(*s.gpu.device));
                moved.setMaterial(s.material(glassDesc(0.2f, 0.0f, {1.0f, 0.6f, 0.3f}, 1.0f)));
                moved.setModelMatrix(glassMatrix());
                CHECK(moved.staticVertices());
                REQUIRE(moved.updateVertices({}).has_value());
                CHECK_FALSE(moved.staticVertices());
                const auto whole = s.render({&back, &moved});
                CHECK(s.renderer->transmissionCopyArea().width == side);
                REQUIRE(whole.size() == partial.size());
                int worst = 0;
                for (std::size_t i = 0; i < whole.size(); ++i)
                    worst = std::max(worst, std::abs(int(whole[i]) - int(partial[i])));
                CHECK(worst <= 1);

                // Verre dépoli : niveaux 2 et au-delà lus, copie entière.
                rd::Mesh frosted = tests::valueOf(plate.create(*s.gpu.device));
                frosted.setMaterial(s.material(glassDesc(0.2f, 0.5f, {1.0f, 0.6f, 0.3f}, 1.0f)));
                frosted.setModelMatrix(glassMatrix());
                (void)s.render({&back, &frosted, &glass});
                CHECK(s.renderer->transmissionCopyArea().width == side);
                s.gpu.expectNoValidationErrors();
            }
        }
    }

    TEST_CASE(
        "G1413 a fully transmissive glass skips what it cannot show: same picture as the whole lighting, reflections of the area lights "
        "included")
    {
        FOR_EACH_BACKEND(backend)
        {
            GlassScene s(backend, 128);
            REQUIRE(s.gpu.device);
            const std::vector<rd::Light> all{
                rd::directionalLight({.direction = {-0.3f, -0.8f, -0.6f}, .intensity = 0.8f}),
                rd::pointLight({.position = {-1.0f, 1.5f, -1.5f}, .color = {1.0f, 0.8f, 0.6f}, .intensity = 2.0f, .range = 12.0f}),
                rd::rectLight(
                    {.position = {0.8f, 1.6f, -2.0f}, .direction = {0.0f, -1.0f, -0.6f}, .width = 1.2f, .height = 0.3f, .intensity = 5.0f}),
                rd::diskLight({.position = {-1.2f, -0.4f, -1.5f},
                               .direction = {0.6f, 0.2f, -1.0f},
                               .radius = 0.3f,
                               .color = {0.5f, 0.7f, 1.0f},
                               .intensity = 4.0f})};
            s.lights->setAmbientLight({1, 1, 1}, 0.1f);
            rd::Mesh back = background(s);
            rd::MeshBuilder builder(rd::MeshLayout::kPbr);
            builder.addSphere(glm::vec3(1.0f), glm::vec4(1.0f), glm::vec3(0.0f), 32, 48);
            const auto glass = [&](float roughness, float transmission)
            {
                rd::PbrMaterialDesc d = glassDesc(0.6f, roughness, {0.9f, 1.0f, 0.95f}, 2.0f);
                d.params.transmission = transmission;
                rd::Mesh ball = tests::valueOf(builder.create(*s.gpu.device));
                ball.setMaterial(s.material(d));
                ball.setModelMatrix(glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, -4)));
                return s.render({&back, &ball});
            };
            const auto difference = [](const std::vector<std::uint8_t> &a, const std::vector<std::uint8_t> &b)
            {
                int worst = 0;
                for (std::size_t i = 0; i < a.size(); ++i)
                    worst = std::max(worst, std::abs(int(a[i]) - int(b[i])));
                return worst;
            };
            for (const float roughness : {0.0f, 0.08f, 0.3f})
            {
                CAPTURE(roughness);
                s.lights->addLights(all);
                // 0,9999 : il reste un dix-millième du diffus, donc rien n'est sauté ; à l'écran, c'est le même verre.
                const auto whole = glass(roughness, 0.9999f);
                CHECK(difference(glass(roughness, 1.0f), whole) <= 1);
                // Le reflet des lampes est bien dans l'image : sans elles, elle est différente.
                while (!s.lights->lights().empty())
                    s.lights->removeLight(std::size_t{0});
                CHECK(difference(glass(roughness, 1.0f), whole) > 20);
            }
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("M10bis-L9 transmission 0 gives the material and the image of before, byte for byte; parameters are checked")
    {
        FOR_EACH_BACKEND(backend)
        {
            GlassScene s(backend, 64);
            REQUIRE(s.gpu.device);
            s.lights->addLight(rd::directionalLight({0.3f, 0.4f, 1.0f}, {1, 1, 1}, 0.9f));
            s.lights->setAmbientLight({1, 1, 1}, 0.1f);
            rd::Mesh back = background(s);
            rd::MeshBuilder plate(rd::MeshLayout::kPbr);
            plate.addPlane({2.0f, 2.0f});
            // Matériau glTF avec KHR_materials_transmission à 0 (et un volume) : mêmes bits, même image qu'un matériau sans l'extension.
            as::Model model;
            as::MaterialData plain;
            plain.baseColorFactor = {0.7f, 0.7f, 0.8f, 1.0f};
            plain.metallicFactor = 0.0f;
            plain.roughnessFactor = 0.2f;
            as::MaterialData zero = plain;
            zero.transmission = as::TransmissionData{0.0f, {}};
            zero.volume = as::VolumeData{1.0f, {}, 0.5f, {0.2f, 0.4f, 0.9f}};
            zero.ior = 1.33f;
            as::TextureCache textures(*s.gpu.device);
            const rd::PbrMaterialDesc plainDesc = tests::valueOf(as::pbrMaterialDesc(model, plain, textures, "plain"));
            const rd::PbrMaterialDesc zeroDesc = tests::valueOf(as::pbrMaterialDesc(model, zero, textures, "zero"));
            CHECK_FALSE(zeroDesc.transmission);
            CHECK(zeroDesc.features() == plainDesc.features());
            std::vector<std::uint8_t> images[2];
            for (int i = 0; i < 2; ++i)
            {
                rd::Mesh m = tests::valueOf(plate.create(*s.gpu.device));
                m.setMaterial(s.material(i == 0 ? plainDesc : zeroDesc));
                m.setModelMatrix(glassMatrix());
                images[i] = s.render({&back, &m});
                CHECK_FALSE(contains(s.renderer->renderGraph().executionOrder(), "transmission.copy"));
                CHECK(s.renderer->transmissionDrawCount() == 0);
            }
            CHECK(images[0] == images[1]);
            // Un facteur > 0 : la transmission est lue (bit, ior et volume repris de glTF).
            as::MaterialData half = zero;
            half.transmission->factor = 0.5f;
            const rd::PbrMaterialDesc halfDesc = tests::valueOf(as::pbrMaterialDesc(model, half, textures, "half"));
            CHECK(halfDesc.transmission);
            CHECK(halfDesc.params.transmission == doctest::Approx(0.5f));
            CHECK(halfDesc.params.ior == doctest::Approx(1.33f));
            CHECK(halfDesc.params.thickness == doctest::Approx(1.0f));
            CHECK(halfDesc.params.attenuationDistance == doctest::Approx(0.5f));
            CHECK(halfDesc.params.attenuationColor.z == doctest::Approx(0.9f));
            // Réglages hors des bornes de Khronos : refusés.
            for (const auto &bad :
                 std::vector<std::function<void(rd::PbrParams &)>>{[](rd::PbrParams &p) { p.transmission = 1.5f; }, [](rd::PbrParams &p)
                                                                   { p.ior = 0.5f; }, [](rd::PbrParams &p) { p.thickness = -1.0f; },
                                                                   [](rd::PbrParams &p) { p.attenuationDistance = -2.0f; },
                                                                   [](rd::PbrParams &p) { p.attenuationColor = {2.0f, 0.0f, 0.0f}; }})
            {
                rd::PbrMaterialDesc d = glassDesc(0.5f, 0.1f, glm::vec3(1.0f), 0.0f);
                bad(d.params);
                auto created = rd::PbrMaterial::create(*s.gpu.device, d, s.defaults);
                REQUIRE_FALSE(created.has_value());
                CHECK((created.error().code == orosmo::core::ErrorCode::kInvalidArgument));
            }
            // Cartes de transmission et d'épaisseur différentes : une seule liaison (15), l'épaisseur est ignorée avec un avertissement.
            {
                rd::PbrMaterialDesc d = glassDesc(0.5f, 0.1f, glm::vec3(1.0f), 0.0f);
                d.maps[std::size_t(rd::PbrMap::kTransmission)] = texture(*s.gpu.device, 1, 1, {255, 0, 0, 255});
                d.maps[std::size_t(rd::PbrMap::kThickness)] = texture(*s.gpu.device, 1, 1, {0, 255, 0, 255});
                const std::size_t before = warningsContaining("thickness map differs");
                const auto m = s.material(d);
                CHECK(warningsContaining("thickness map differs") == before + 1);
                CHECK((m->features() & (rd::kPbrTransmissionMap | rd::kPbrThicknessMap)) == rd::kPbrTransmissionMap);
                d.maps[std::size_t(rd::PbrMap::kThickness)] = d.maps[std::size_t(rd::PbrMap::kTransmission)];
                CHECK((s.material(d)->features() & (rd::kPbrTransmissionMap | rd::kPbrThicknessMap)) ==
                      (rd::kPbrTransmissionMap | rd::kPbrThicknessMap));
                d.maps[std::size_t(rd::PbrMap::kTransmission)] = nullptr;
                CHECK((s.material(d)->features() & (rd::kPbrTransmissionMap | rd::kPbrThicknessMap)) == rd::kPbrThicknessMap);
            }
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("M10bis-L9 a hand-written glTF with transmission, volume and ior (one texture for both maps) reaches the picture")
    {
        tests::TempDir dir("engine_transmission");
        // Carré 2 × 2 à z = -3 face à la caméra : positions, normales, UV, indices (uint16), en base64 dans le fichier.
        std::vector<std::byte> bin;
        const auto put = [&bin](const auto &value)
        {
            const auto *b = reinterpret_cast<const std::byte *>(&value);
            bin.insert(bin.end(), b, b + sizeof(value));
        };
        for (const glm::vec3 p : {glm::vec3(-1, -1, -3), glm::vec3(1, -1, -3), glm::vec3(1, 1, -3), glm::vec3(-1, 1, -3)})
            put(p);
        for (int i = 0; i < 4; ++i)
            put(glm::vec3(0, 0, 1));
        for (const glm::vec2 uv : {glm::vec2(0, 1), glm::vec2(1, 1), glm::vec2(1, 0), glm::vec2(0, 0)})
            put(uv);
        for (const std::uint16_t i : {0, 1, 2, 0, 2, 3})
            put(i);
        static constexpr char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string b64;
        for (std::size_t i = 0; i < bin.size(); i += 3)
        {
            const std::uint32_t n = (std::to_integer<std::uint32_t>(bin[i]) << 16) |
                                    (i + 1 < bin.size() ? std::to_integer<std::uint32_t>(bin[i + 1]) << 8 : 0u) |
                                    (i + 2 < bin.size() ? std::to_integer<std::uint32_t>(bin[i + 2]) : 0u);
            b64 += kB64[(n >> 18) & 63];
            b64 += kB64[(n >> 12) & 63];
            b64 += i + 1 < bin.size() ? kB64[(n >> 6) & 63] : '=';
            b64 += i + 2 < bin.size() ? kB64[n & 63] : '=';
        }
        // Une texture : R = transmission (1), G = épaisseur (1), comme les exemples de Khronos.
        rd::Image maps;
        maps.width = maps.height = 2;
        maps.rgba.assign(16, 255);
        for (std::size_t i = 2; i < maps.rgba.size(); i += 4)
            maps.rgba[i] = 0;
        REQUIRE(rd::savePng(maps, dir.path / "glass.png").has_value());
        const std::string json = R"({"asset":{"version":"2.0"},
 "extensionsUsed":["KHR_materials_transmission","KHR_materials_volume","KHR_materials_ior"],
 "buffers":[{"byteLength":)" + std::to_string(bin.size()) +
                                 R"(,"uri":"data:application/octet-stream;base64,)" + b64 + R"("}],
 "bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":48},
                {"buffer":0,"byteOffset":96,"byteLength":32},{"buffer":0,"byteOffset":128,"byteLength":12}],
 "accessors":[{"bufferView":0,"componentType":5126,"count":4,"type":"VEC3","min":[-1,-1,-3],"max":[1,1,-3]},
              {"bufferView":1,"componentType":5126,"count":4,"type":"VEC3"},
              {"bufferView":2,"componentType":5126,"count":4,"type":"VEC2"},
              {"bufferView":3,"componentType":5123,"count":6,"type":"SCALAR"}],
 "images":[{"uri":"glass.png"}],
 "textures":[{"source":0}],
 "materials":[{"name":"green glass","pbrMetallicRoughness":{"baseColorFactor":[1,1,1,1],"metallicFactor":0,"roughnessFactor":0.05},
   "extensions":{"KHR_materials_transmission":{"transmissionFactor":1,"transmissionTexture":{"index":0}},
                 "KHR_materials_volume":{"thicknessFactor":0.5,"thicknessTexture":{"index":0},"attenuationDistance":0.25,
                                         "attenuationColor":[0.3,0.9,0.4]},
                 "KHR_materials_ior":{"ior":1.45}}}],
 "meshes":[{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3,"material":0}]}],
 "nodes":[{"mesh":0}],"scenes":[{"nodes":[0]}],"scene":0})";
        std::ofstream(dir.path / "glass.gltf", std::ios::binary) << json;
        auto loaded = as::loadGltf(dir.path / "glass.gltf");
        REQUIRE_MESSAGE(loaded.has_value(), (loaded ? "" : loaded.error().message));
        REQUIRE(loaded->materials.size() == 1);
        as::Model opaqueModel = *loaded;
        opaqueModel.materials[0].transmission.reset();
        opaqueModel.materials[0].volume.reset();

        FOR_EACH_BACKEND(backend)
        {
            GlassScene s(backend, 32);
            REQUIRE(s.gpu.device);
            rd::Mesh back = background(s);
            as::TextureCache textures(*s.gpu.device);
            rd::PbrShaderCache shaders(*s.library, shaderDir());
            const auto modelOf = [&](const as::Model &m, const char *key)
            {
                as::RenderModelOptions options;
                options.sourceKey = key;
                return tests::valueOf(as::RenderModel::create(*s.gpu.device, m, textures, shaders, s.defaults, options));
            };
            as::RenderModel glass = modelOf(*loaded, "glass");
            const std::uint32_t f = glass.materials()[0]->features();
            CHECK((f & (rd::kPbrTransmission | rd::kPbrTransmissionMap | rd::kPbrThicknessMap)) ==
                  (rd::kPbrTransmission | rd::kPbrTransmissionMap | rd::kPbrThicknessMap));
            CHECK(rd::pbrSampledTextureCount(f) == 7); // 5 de base + la copie de la scène + une carte (canaux partagés)
            CHECK(glass.materials()[0]->blend() == rd::BlendMode::kTransmission);
            const rd::PbrParams &p = glass.materials()[0]->params();
            CHECK(p.ior == doctest::Approx(1.45f));
            CHECK(p.thickness == doctest::Approx(0.5f));
            CHECK(p.attenuationDistance == doctest::Approx(0.25f));
            CHECK(p.attenuationColor.y == doctest::Approx(0.9f));
            as::RenderModel opaque = modelOf(opaqueModel, "opaque");
            CHECK((opaque.materials()[0]->features() & rd::kPbrTransmission) == 0u);
            const auto drawBoth = [&](as::RenderModel &model)
            {
                return s.renderWith(
                    [&]
                    {
                        REQUIRE(s.renderer->drawMesh(back).has_value());
                        auto drawn = model.draw(*s.renderer, s.camera);
                        INFO((drawn ? std::string() : drawn.error().message));
                        REQUIRE(drawn.has_value());
                    });
            };
            const auto withGlass = drawBoth(glass);
            CHECK(contains(s.renderer->renderGraph().executionOrder(), "transmission"));
            const auto without = drawBoth(opaque);
            CHECK_FALSE(contains(s.renderer->renderGraph().executionOrder(), "transmission"));
            // Centre : le carré opaque est blanc mat sans lumière (noir) ; le verre laisse voir le fond, teinté de vert (épaisseur 0,5 ×
            // texture 1, atténuation à 0,25 : (0,3 ; 0,9 ; 0,4)²).
            const std::size_t centre = (16 * 32 + 16) * 4;
            MESSAGE(std::string(tests::backendName(backend)), ": centre opaque ", int(without[centre]), ",", int(without[centre + 1]), ",",
                    int(without[centre + 2]), "; glass ", int(withGlass[centre]), ",", int(withGlass[centre + 1]), ",",
                    int(withGlass[centre + 2]));
            CHECK(int(without[centre]) + int(without[centre + 1]) + int(without[centre + 2]) <= 3);
            CHECK(withGlass[centre + 1] > withGlass[centre]);
            CHECK(withGlass[centre + 1] > withGlass[centre + 2]);
            CHECK(int(withGlass[centre]) + int(withGlass[centre + 1]) + int(withGlass[centre + 2]) > 30);
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("M10bis-L9 PBR blended materials go through the weighted blended OIT when it is on (G1101); sorted: the same as before")
    {
        constexpr std::uint32_t kSize = 48;
        FOR_EACH_BACKEND(backend)
        {
            const std::string api(tests::backendName(backend));
            GlassScene s(backend, kSize, true);
            REQUIRE(s.gpu.device);
            rd::Mesh back = background(s);
            rd::MeshBuilder plate(rd::MeshLayout::kPbr);
            plate.addPlane({2.0f, 2.0f});
            rd::PbrMaterialDesc d;
            d.name = "half";
            d.unlit = true; // couleur exacte : le mélange se lit directement
            d.params.baseColorFactor = {0.2f, 0.9f, 0.3f, 0.5f};
            d.blend = rd::BlendMode::kBlend;
            rd::Mesh half = tests::valueOf(plate.create(*s.gpu.device));
            half.setMaterial(s.material(d));
            half.setModelMatrix(glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, -4)) *
                                glm::rotate(glm::mat4(1.0f), glm::radians(90.0f), glm::vec3(1, 0, 0)));
            // Trié (défaut) : dessiné dans la passe de scène, la TransparentFeature ne reçoit rien (comme avant le lot).
            const auto sorted = s.render({&back, &half});
            CHECK(s.transparents->stats().submitted == 0);
            CHECK_FALSE(contains(s.renderer->renderGraph().executionOrder(), rd::TransparentFeature::kOitAccumulatePass));
            // OIT pondéré : accumulé par la TransparentFeature ; une couche seule = le même mélange (à l'arrondi des demi-flottants).
            s.renderer->setTransparencyMode(rd::TransparencyMode::kWeightedBlended);
            const auto weighted = s.render({&back, &half});
            CHECK(s.transparents->stats().weightedBlended == 1);
            const auto order = s.renderer->renderGraph().executionOrder();
            CHECK(contains(order, rd::TransparentFeature::kOitAccumulatePass));
            CHECK(contains(order, rd::TransparentFeature::kOitResolvePass));
            int worst = 0;
            for (std::size_t i = 0; i < sorted.size(); ++i)
                worst = std::max(worst, std::abs(int(sorted[i]) - int(weighted[i])));
            const std::size_t centre = (std::size_t(kSize / 2) * kSize + kSize / 2) * 4;
            MESSAGE(api, ": centre sorted ", int(sorted[centre]), ",", int(sorted[centre + 1]), ",", int(sorted[centre + 2]), "; weighted ",
                    int(weighted[centre]), ",", int(weighted[centre + 1]), ",", int(weighted[centre + 2]), "; max difference ", worst,
                    "/255");
            CHECK(worst <= 2);
            // Un modèle glTF BLEND (RenderModel) : aussi accumulé.
            as::Model model;
            as::MeshPrimitive prim;
            prim.positions = {{-1, -1, -3}, {1, -1, -3}, {1, 1, -3}, {-1, 1, -3}};
            prim.normals.assign(4, {0, 0, 1});
            prim.uv0 = {{0, 1}, {1, 1}, {1, 0}, {0, 0}};
            prim.indices = {0, 1, 2, 0, 2, 3};
            prim.material = 0;
            model.meshes.push_back({"quad", {prim}});
            model.materials.push_back({});
            model.materials.back().baseColorFactor = {0.9f, 0.2f, 0.2f, 0.4f};
            model.materials.back().alphaMode = as::AlphaMode::kBlend;
            model.materials.back().unlit = true;
            model.nodes.resize(1);
            model.nodes[0].mesh = 0;
            model.scenes.push_back({"s", {0}});
            model.defaultScene = 0;
            as::TextureCache textures(*s.gpu.device);
            rd::PbrShaderCache shaders(*s.library, shaderDir());
            as::RenderModelOptions options;
            options.sourceKey = "blend";
            as::RenderModel blend = tests::valueOf(as::RenderModel::create(*s.gpu.device, model, textures, shaders, s.defaults, options));
            (void)s.renderWith(
                [&]
                {
                    REQUIRE(s.renderer->drawMesh(back).has_value());
                    REQUIRE(blend.draw(*s.renderer, s.camera).has_value());
                });
            CHECK(s.transparents->stats().weightedBlended == 1);
            s.renderer->setTransparencyMode(rd::TransparencyMode::kSorted);
            CHECK(s.render({&back, &half}) == sorted);
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("M10bis-L20 transparent receiver: the first feature that receives transparents gets the PBR blended meshes under the "
              "weighted blended OIT; TransparentFeature through it gives the same bytes as its direct submit")
    {
        // Plugins qui ne dessinent rien : l'un garde le défaut de RenderFeature (ne reçoit pas), l'autre note ce qu'il reçoit.
        struct Plain final : rd::RenderFeature
        {
            std::string name() const override { return "l20.plain"; }
            orosmo::core::Result<> declarePasses(rd::RenderGraphBuilder &) override { return {}; }
        };
        struct Recorder final : rd::RenderFeature
        {
            bool receives = true;
            std::vector<std::pair<const rd::Mesh *, rd::BlendMode>> received;
            std::string name() const override { return "l20.recorder"; }
            orosmo::core::Result<> declarePasses(rd::RenderGraphBuilder &) override { return {}; }
            bool receivesTransparents() const noexcept override { return receives; }
            orosmo::core::Result<> receiveTransparent(rd::SceneRenderer &, rd::Mesh &mesh, rd::BlendMode mode) override
            {
                received.emplace_back(&mesh, mode);
                return {};
            }
        };
        constexpr std::uint32_t kSize = 32;
        FOR_EACH_BACKEND(backend)
        {
            GlassScene s(backend, kSize);
            REQUIRE(s.gpu.device);
            rd::Mesh back = background(s);
            rd::MeshBuilder plate(rd::MeshLayout::kPbr);
            plate.addPlane({2.0f, 2.0f});
            rd::PbrMaterialDesc d;
            d.name = "half";
            d.unlit = true;
            d.params.baseColorFactor = {0.2f, 0.9f, 0.3f, 0.5f};
            d.blend = rd::BlendMode::kBlend;
            rd::Mesh half = tests::valueOf(plate.create(*s.gpu.device));
            half.setMaterial(s.material(d));
            half.setModelMatrix(glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, -4)) *
                                glm::rotate(glm::mat4(1.0f), glm::radians(90.0f), glm::vec3(1, 0, 0)));

            // Le défaut de RenderFeature : ne reçoit pas, et refuse si on l'appelle quand même.
            rd::RenderFeature *plain = tests::valueOf(s.renderer->addFeature(std::make_unique<Plain>()));
            CHECK_FALSE(plain->receivesTransparents());
            Recorder *recorder = static_cast<Recorder *>(tests::valueOf(s.renderer->addFeature(std::make_unique<Recorder>())));
            const auto backOnly = s.render({&back});
            // Trié (défaut) : rien n'est confié, le maillage mélangé est dans la passe de scène.
            const auto sorted = s.render({&back, &half});
            CHECK(recorder->received.empty());
            CHECK(sorted != backOnly);
            // OIT pondéré : le premier receveur (pas le plugin ordinaire déclaré avant lui) reçoit le maillage mélangé, pas l'opaque.
            s.renderer->setTransparencyMode(rd::TransparencyMode::kWeightedBlended);
            const auto received = s.render({&back, &half});
            REQUIRE(recorder->received.size() == 1);
            CHECK(recorder->received[0].first == &half);
            CHECK((recorder->received[0].second == rd::BlendMode::kBlend));
            CHECK(received == backOnly); // le receveur ne l'a pas dessiné
            const auto refused = plain->receiveTransparent(*s.renderer, half, rd::BlendMode::kBlend);
            REQUIRE_FALSE(refused.has_value());
            CHECK((refused.error().code == orosmo::core::ErrorCode::kUnsupported));

            // Une TransparentFeature enregistrée après le premier receveur ne reçoit rien.
            auto feature = tests::valueOf(rd::TransparentFeature::create(*s.gpu.device, *s.library, *s.pipelines, shaderDir()));
            CHECK(feature->receivesTransparents());
            auto *transparents = static_cast<rd::TransparentFeature *>(tests::valueOf(s.renderer->addFeature(std::move(feature))));
            recorder->received.clear();
            (void)s.render({&back, &half});
            CHECK(recorder->received.size() == 1);
            CHECK(transparents->stats().submitted == 0);
            // Seule receveuse (le plugin qui notait ne reçoit plus) : mêmes octets que son dépôt direct, ce que faisait drawMesh
            // avant L20 (`submit` avec TransparentMaterial{mode, alpha 1}).
            recorder->receives = false;
            const auto viaReceiver = s.render({&back, &half});
            CHECK(transparents->stats().weightedBlended == 1);
            const auto direct = s.renderWith(
                [&]
                {
                    REQUIRE(s.renderer->drawMesh(back).has_value());
                    REQUIRE(transparents->submit(*s.renderer, half, rd::TransparentMaterial{.mode = rd::BlendMode::kBlend, .alpha = 1.0f})
                                .has_value());
                });
            CHECK(transparents->stats().weightedBlended == 1);
            CHECK(viaReceiver == direct);
            CHECK(viaReceiver != backOnly);
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("M10bis-L9 indicative GPU cost of the transmission passes, and before / after pictures with OROSMO_TEST_DUMP")
    {
        constexpr std::uint32_t kPicture = 384, kCost = 1024;
        const char *dumpFolder = std::getenv("OROSMO_TEST_DUMP");
        // Fond en damier coloré (texture 8 × 8, sans éclairage) et une sphère de verre teinté devant, éclairés par une lumière.
        std::vector<std::uint8_t> checker;
        for (int y = 0; y < 8; ++y)
            for (int x = 0; x < 8; ++x)
            {
                const bool odd = (x + y) % 2 != 0;
                const std::array<std::uint8_t, 4> c =
                    odd ? std::array<std::uint8_t, 4>{235, 225, 205, 255}
                        : std::array<std::uint8_t, 4>{std::uint8_t(40 + x * 25), 70, std::uint8_t(200 - y * 20), 255};
                checker.insert(checker.end(), c.begin(), c.end());
            }
        FOR_EACH_BACKEND(backend)
        {
            const std::string api(tests::backendName(backend));
            const auto makeBackground = [&](GlassScene &s)
            {
                rd::MeshBuilder builder(rd::MeshLayout::kPbr);
                builder.addPlane({16.0f, 16.0f});
                rd::Mesh mesh = tests::valueOf(builder.create(*s.gpu.device));
                rd::PbrMaterialDesc d;
                d.name = "checker";
                d.unlit = true;
                d.maps[std::size_t(rd::PbrMap::kBaseColor)] = texture(*s.gpu.device, 8, 8, checker);
                mesh.setMaterial(s.material(d));
                mesh.setModelMatrix(glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, -8)) *
                                    glm::rotate(glm::mat4(1.0f), glm::radians(90.0f), glm::vec3(1, 0, 0)));
                return mesh;
            };
            struct Variant
            {
                const char *name;
                bool transmission;
                float thickness, roughness;
                glm::vec3 tint;
            };
            const Variant variants[] = {{"opaque", false, 0.0f, 0.1f, glm::vec3(1.0f)},
                                        {"glass", true, 2.0f, 0.05f, glm::vec3(1.0f)},
                                        {"tinted-glass", true, 2.0f, 0.05f, {0.35f, 0.75f, 1.0f}},
                                        {"frosted-glass", true, 2.0f, 0.45f, glm::vec3(1.0f)}};
            const auto glassOf = [&](GlassScene &s, const Variant &v)
            {
                rd::PbrMaterialDesc d = glassDesc(v.thickness, v.roughness, v.tint, 1.5f);
                d.name = v.name;
                d.transmission = v.transmission;
                d.params.baseColorFactor = v.transmission ? glm::vec4(1.0f) : glm::vec4(0.75f, 0.78f, 0.85f, 1.0f);
                return s.material(d);
            };
            if (dumpFolder != nullptr)
            {
                GlassScene s(backend, kPicture);
                REQUIRE(s.gpu.device);
                s.lights->addLight(rd::directionalLight({0.5f, 0.6f, 0.8f}, {1, 1, 1}, 1.2f));
                s.lights->setAmbientLight({1, 1, 1}, 0.2f);
                rd::Mesh back = makeBackground(s);
                rd::MeshBuilder sphere(rd::MeshLayout::kPbr);
                sphere.addSphere(glm::vec3(1.0f), glm::vec4(1.0f), glm::vec3(0.0f, 0.0f, -3.5f), 64, 128);
                for (const Variant &v : variants)
                {
                    rd::Mesh mesh = tests::valueOf(sphere.create(*s.gpu.device));
                    mesh.setMaterial(glassOf(s, v));
                    rd::Image image;
                    image.width = image.height = kPicture;
                    image.rgba = s.render({&back, &mesh});
                    for (std::size_t i = 3; i < image.rgba.size(); i += 4)
                        image.rgba[i] = 255;
                    const fs::path path = fs::path(dumpFolder) / (api + "-transmission-" + v.name + ".png");
                    const auto saved = rd::savePng(image, path);
                    CHECK_MESSAGE(saved.has_value(), (path.string() + ": " + (saved ? std::string() : saved.error().message)));
                }
                s.gpu.expectNoValidationErrors();
            }

            // Coût : la sphère couvre une grande part d'une image 1024² ; image entière, la plus courte de 6.
            GlassScene s(backend, kCost);
            REQUIRE(s.gpu.device);
            if (!s.gpu->capabilities().timestampQueries)
            {
                MESSAGE(api, ": no timestamp queries, cost not measured");
                continue;
            }
            s.lights->addLight(rd::directionalLight({0.5f, 0.6f, 0.8f}, {1, 1, 1}, 1.2f));
            rd::Mesh back = makeBackground(s);
            rd::MeshBuilder sphere(rd::MeshLayout::kPbr);
            sphere.addSphere(glm::vec3(1.6f), glm::vec4(1.0f), glm::vec3(0.0f, 0.0f, -3.5f), 64, 128);
            rd::GpuTimer timer(*s.gpu.device, "transmission.frame");
            std::optional<double> opaqueCost;
            for (const Variant &v : {variants[0], variants[1], variants[3]})
            {
                rd::Mesh mesh = tests::valueOf(sphere.create(*s.gpu.device));
                mesh.setMaterial(glassOf(s, v));
                double best = 1e30;
                bool measured = true;
                for (int i = 0; i < 6; ++i)
                {
                    (void)s.render({&back, &mesh}, &timer);
                    s.gpu->waitIdle();
                    const auto elapsed = timer.elapsed();
                    if (!elapsed)
                    {
                        measured = false;
                        break;
                    }
                    best = std::min(best, std::chrono::duration<double, std::milli>(*elapsed).count());
                }
                if (!measured)
                {
                    MESSAGE(api, " ", std::string(v.name), ": timer not ready");
                    continue;
                }
                if (!opaqueCost)
                    opaqueCost = best;
                MESSAGE(api, " ", std::string(v.name), ": ", best, " ms per 1024x1024 frame (", best - *opaqueCost,
                        " ms more than the opaque sphere)");
            }
            s.gpu.expectNoValidationErrors();
        }
    }
}
