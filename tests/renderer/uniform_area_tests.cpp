// G1494 : dans une zone presque unie, EASU (FSR 1) s'arrête avant ses calculs les plus longs : comparé à lui-même compilé sans ce
// raccourci (OROSMO_NO_UNIFORM_AREA). G1495 : `stableClip` du TAA et du TAAU : même raccourci, et un arrondi de l'historique ne change plus
// l'écrêtage. Shaders dessinés seuls, sur une image qui a des aplats, des dégradés doux, des contours et du bruit. Sur chaque backend.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/gpu_fixture.hpp"

#include <orosmo/renderer/fsr1.hpp>
#include <orosmo/renderer/pipeline_cache.hpp>
#include <orosmo/renderer/post_effects.hpp>
#include <orosmo/renderer/shader_library.hpp>

#include <glm/glm.hpp>
#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace rd = orosmo::renderer;

namespace
{

constexpr Format kFloat = Format::kRGBA16Float;
constexpr std::uint32_t kSize = 96; // côté des images du TAA et du TAAU
constexpr float kTexel = 1.0f / static_cast<float>(kSize);

std::filesystem::path shaderDir() { return tests::repoRoot(__FILE__) / "shaders" / "rhi"; }

// Bruit reproductible dans [0, 1).
float noise(std::uint32_t x, std::uint32_t y, std::uint32_t seed)
{
    std::uint32_t h = x * 374761393u + y * 668265263u + seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return static_cast<float>((h ^ (h >> 16)) & 0xFFFFFFu) / 16777216.0f;
}

// Quatre bandes : aplat, dégradé doux (moins d'un niveau par pixel), contours francs, bruit. `amount` : bruit ajouté partout.
glm::vec4 chart(std::uint32_t x, std::uint32_t y, std::uint32_t size, float amount, std::uint32_t seed)
{
    const float u = static_cast<float>(x) / static_cast<float>(size);
    glm::vec3 c{0.4f, 0.25f, 0.1f};
    switch (4 * y / size)
    {
        case 1:
            c = {0.2f + 0.05f * u, 0.5f - 0.04f * u, 0.7f};
            break;
        case 2:
            c = (x / 5 + y / 7) % 2 == 0 ? glm::vec3(0.9f, 0.8f, 0.1f) : glm::vec3(0.05f, 0.1f, 0.3f);
            break;
        case 3:
            c = glm::vec3(noise(x, y, 1), noise(x, y, 2), noise(x, y, 3));
            break;
        default:
            break;
    }
    return {c * (1.0f + amount * (noise(x, y, seed) - 0.5f)), 1.0f};
}

struct Bench
{
    Gpu gpu;
    std::unique_ptr<rd::ShaderLibrary> library;
    std::unique_ptr<rd::PipelineCache> pipelines;
    std::shared_ptr<rd::PostContext> context;

    explicit Bench(Backend backend) : gpu(backend, {8, 8})
    {
        if (!gpu.device)
        {
            return;
        }
        library = std::make_unique<rd::ShaderLibrary>(*gpu.device);
        pipelines = std::make_unique<rd::PipelineCache>(*gpu.device);
        auto created = rd::PostContext::create(*gpu.device, *library, *pipelines, shaderDir());
        REQUIRE(created.has_value());
        context = *created;
    }

    template <typename Texel> TextureHandle texture(std::uint32_t size, const Texel &texel)
    {
        std::vector<std::uint64_t> data(std::size_t{size} * size);
        for (std::uint32_t y = 0; y < size; ++y)
        {
            for (std::uint32_t x = 0; x < size; ++x)
            {
                data[std::size_t{y} * size + x] = glm::packHalf4x16(texel(x, y));
            }
        }
        TextureDesc desc;
        desc.format = kFloat;
        desc.size = {size, size, 1};
        desc.usage = TextureUsage::kSampled | TextureUsage::kCopyDst;
        auto made = gpu->createTexture(desc);
        REQUIRE(made.has_value());
        REQUIRE(gpu->updateTexture(*made, {}, std::as_bytes(std::span(data))).has_value());
        return *made;
    }

    // Dessine `file` dans `targets` cibles RGBA16F de côté `size`, et les rend.
    std::vector<std::vector<glm::vec4>> draw(const std::string &file, const std::vector<rd::Define> &defines,
                                             const std::vector<std::pair<TextureHandle, bool>> &inputs, std::span<const std::byte> push,
                                             std::uint32_t size, std::size_t targets)
    {
        auto program = context->fullscreenProgram(file, defines);
        INFO((program ? std::string() : program.error().message));
        REQUIRE(program.has_value());
        rd::GraphicsState state;
        state.raster.cull = CullMode::kNone;
        state.colorTargets.assign(targets, ColorTargetState{.format = kFloat});
        auto pipeline = pipelines->graphics(**program, state);
        REQUIRE(pipeline.has_value());
        BindGroupDesc desc;
        for (std::uint32_t i = 0; i < inputs.size(); ++i)
        {
            desc.entries.push_back({.binding = i,
                                    .type = BindingType::kSampledTexture,
                                    .texture = inputs[i].first,
                                    .sampler = inputs[i].second ? context->linearSampler() : context->nearestSampler()});
        }
        auto group = gpu->createBindGroup(desc);
        REQUIRE(group.has_value());
        RenderPassDesc pass;
        std::vector<TextureHandle> outputs;
        for (std::size_t i = 0; i < targets; ++i)
        {
            outputs.push_back(gpu.target(kFloat, {size, size}));
            pass.colors.push_back({.texture = outputs.back(), .load = LoadOp::kDontCare});
        }
        gpu.run(
            [&](CommandEncoder &e)
            {
                e.beginRenderPass(pass);
                e.setPipeline(*pipeline);
                e.setBindGroup(1, *group);
                e.setPushConstants(push);
                e.draw(3);
                e.endRenderPass();
            });
        std::vector<std::vector<glm::vec4>> images;
        for (const TextureHandle output : outputs)
        {
            auto raw = gpu->readTexture(output);
            REQUIRE(raw.has_value());
            std::vector<glm::vec4> &image = images.emplace_back(std::size_t{size} * size);
            for (std::size_t i = 0; i < image.size(); ++i)
            {
                std::uint64_t texel = 0;
                std::memcpy(&texel, raw->data() + i * sizeof texel, sizeof texel);
                image[i] = glm::unpackHalf4x16(texel);
            }
            gpu->destroy(output);
        }
        gpu->destroy(*group);
        return images;
    }
};

struct Difference
{
    float worst = 0.0f;        // plus grand écart, en niveaux sur 255
    std::size_t changed = 0;   // pixels qui ne sont pas identiques : le raccourci a servi
    std::size_t elsewhere = 0; // parmi eux, ceux de la bande de bruit
};
Difference compare(const std::vector<glm::vec4> &a, const std::vector<glm::vec4> &b)
{
    Difference d;
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        const glm::vec4 apart = glm::abs(a[i] - b[i]);
        const float worst = 255.0f * std::max({apart.r, apart.g, apart.b, apart.a});
        d.worst = std::max(d.worst, worst);
        d.changed += worst > 0.0f ? 1u : 0u;
        d.elsewhere += worst > 0.0f && i >= a.size() * 13 / 16 ? 1u : 0u; // loin de la bande d'à côté
    }
    return d;
}

} // namespace

TEST_SUITE("renderer/uniform-areas")
{
    TEST_CASE("G1494: EASU stops early on a uniform area and stays within one step of the full computation")
    {
        FOR_EACH_BACKEND(backend)
        {
            Bench s(backend);
            REQUIRE(s.gpu.device);
            constexpr std::uint32_t kIn = 86;
            constexpr std::uint32_t kOut = 128;
            const TextureHandle source = s.texture(kIn, [](std::uint32_t x, std::uint32_t y) { return chart(x, y, kIn, 0.0f, 0); });
            const rd::Fsr1EasuConstants push = rd::fsr1EasuConstants({kIn, kIn}, {kIn, kIn}, {kOut, kOut});
            const auto run = [&](const std::vector<rd::Define> &defines)
            { return s.draw("fsr1_easu.frag", defines, {{source, true}}, std::as_bytes(std::span(&push, 1)), kOut, 1).front(); };
            const Difference d = compare(run({}), run({{"OROSMO_NO_UNIFORM_AREA", "1"}}));
            CHECK(d.worst <= 0.5f);
            CHECK(d.changed > 0); // le raccourci sert : le dégradé, où EASU arrondit autrement
            CHECK(d.elsewhere == 0);
            s.gpu->destroy(source);
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE(
        "G1495: stable clip of TAA and TAAU: the history is not read on a uniform area (same picture within one step), and a rounding "
        "of the history no longer changes an edge")
    {
        // Constantes poussées de taa_resolve.frag et de taau_resolve.frag.
        struct TaaPush
        {
            glm::vec4 params{12.0f, 1.0f, 0.5f, 0.0f};
            glm::vec4 flags{0.0f, 1.0f, 0.0f, 0.0f};
            glm::vec4 depth{0.0f, 1.0f, 0.9f, 1.1f}; // profondeur gardée telle quelle
            glm::vec4 size{0.0f};
        };
        struct TaauPush
        {
            glm::vec4 sample{0.2f, -0.1f, 9.0f, 0.0f};
            glm::vec4 params{8.0f, 1.0f, 1.0f, 0.1f};
            glm::vec4 flags{0.0f, 1.0f, 1.0f, 0.0f};
        };
        FOR_EACH_BACKEND(backend)
        {
            Bench s(backend);
            REQUIRE(s.gpu.device);
            const auto uniform = [&](const glm::vec4 &value)
            { return s.texture(kSize, [value](std::uint32_t, std::uint32_t) { return value; }); };
            const TextureHandle motion = uniform(glm::vec4(0.0f));
            const TextureHandle depth = uniform(glm::vec4(0.5f));
            const auto check = [&](const std::string &file, float kept, const auto &push)
            {
                CAPTURE(file);
                const TextureHandle info = uniform({kept, 0.0f, 0.0f, 5.0f});
                const std::vector<rd::Define> stable{{"OROSMO_STABLE_CLIP", "1"}};
                const auto run = [&](const std::vector<rd::Define> &defines, TextureHandle scene, TextureHandle history)
                {
                    return s.draw(file, defines, {{scene, false}, {motion, false}, {depth, false}, {history, true}, {info, false}},
                                  std::as_bytes(std::span(&push, 1)), kSize, 2);
                };
                const TextureHandle scene = s.texture(kSize, [](std::uint32_t x, std::uint32_t y) { return chart(x, y, kSize, 0.0f, 0); });
                // Un peu bruité : ramené au voisinage par l'écrêtage.
                const TextureHandle noisy = s.texture(kSize, [](std::uint32_t x, std::uint32_t y) { return chart(x, y, kSize, 0.06f, 7); });
                const auto quick = run(stable, scene, noisy);
                const auto full = run({stable.front(), {"OROSMO_NO_UNIFORM_AREA", "1"}}, scene, noisy);
                const Difference color = compare(quick[0], full[0]);
                CHECK(color.worst <= 1.0f);
                CHECK(color.changed > kSize * 8);
                CHECK(color.elsewhere == 0);
                CHECK(compare(quick[1], full[1]).changed == 0); // poids, mouvement, profondeur

                // Contour gris (Co et Cg nuls partout) ; historique gris, puis le même avec un pas de demi-flottant de rouge en plus.
                const TextureHandle edge =
                    s.texture(kSize, [](std::uint32_t x, std::uint32_t) { return glm::vec4(glm::vec3(x < 48 ? 0.2f : 0.7f), 1.0f); });
                const TextureHandle gray = uniform({0.45f, 0.45f, 0.45f, 1.0f});
                const TextureHandle rounded = uniform({0.45f + 1.0f / 2048.0f, 0.45f, 0.45f, 1.0f});
                const auto moved = [&](const std::vector<rd::Define> &defines)
                { return compare(run(defines, edge, gray)[0], run(defines, edge, rounded)[0]).worst; };
                CHECK(moved(stable) <= 0.5f);
                CHECK(moved({}) > 4.0f); // réglage par défaut : l'arrondi se voit
                for (const TextureHandle texture : {info, scene, noisy, edge, gray, rounded})
                {
                    s.gpu->destroy(texture);
                }
            };
            TaaPush taa;
            taa.size = {static_cast<float>(kSize), static_cast<float>(kSize), kTexel, kTexel};
            check("taa_resolve.frag", 0.5f, taa);
            const TaauPush taau;
            check("taau_resolve.frag", 4.0f, taau);

            // Échelle de rendu 0,25 : certains pixels sont si loin de tout échantillon que leur poids ne dit plus rien. Le gris reste gris.
            {
                const glm::vec4 value(0.5f, 0.5f, 0.5f, 1.0f);
                const auto gray = [&](std::uint32_t size) { return s.texture(size, [&](std::uint32_t, std::uint32_t) { return value; }); };
                const TextureHandle scene = gray(kSize / 4);
                const TextureHandle history = gray(kSize);
                const TextureHandle still = s.texture(kSize / 4, [](std::uint32_t, std::uint32_t) { return glm::vec4(0.0f); });
                const TextureHandle info = uniform({4.0f, 0.0f, 0.0f, 0.0f});
                for (const bool first : {false, true})
                {
                    CAPTURE(first);
                    TaauPush push;
                    push.sample = {0.12f, 0.12f, 9.0f, 0.0f};
                    push.flags.x = first ? 1.0f : 0.0f; // sans historique
                    const auto image = s.draw("taau_resolve.frag", {{"OROSMO_STABLE_CLIP", "1"}},
                                              {{scene, false}, {still, false}, {still, false}, {history, true}, {info, false}},
                                              std::as_bytes(std::span(&push, 1)), kSize, 2)
                                           .front();
                    CHECK(compare(image, std::vector<glm::vec4>(image.size(), value)).worst <= 0.5f);
                }
                for (const TextureHandle texture : {scene, history, still, info})
                {
                    s.gpu->destroy(texture);
                }
            }
            s.gpu->destroy(motion);
            s.gpu->destroy(depth);
            s.gpu.expectNoValidationErrors();
        }
    }
}
