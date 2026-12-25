// RHI-02 (lot B3) : couche de ressources de rendu au-dessus du RHI : tampons, textures, cibles de rendu, images, shaders,
// pipelines, minuterie GPU. Contexte hors écran ; sans pilote OpenGL 4.3 chaque test s'arrête avec un avertissement.
#include <doctest/doctest.h>

#include "support/test_support.hpp"
#include "renderer/repo_paths.hpp"
#include "rhi/gpu_fixture.hpp"
#include "support/temp_dir.hpp"

#include <orosmo/renderer/bind_group_cache.hpp>
#include <orosmo/renderer/fullscreen_blit.hpp>
#include <orosmo/renderer/gpu_buffer.hpp>
#include <orosmo/renderer/gpu_timer.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/pipeline_cache.hpp>
#include <orosmo/renderer/render_target.hpp>
#include <orosmo/renderer/shader_library.hpp>
#include <orosmo/renderer/texture.hpp>

#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;
namespace rd = orosmo::renderer;

namespace
{

constexpr const char *kFullscreenVs450 = R"(#version 450
void main() { vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2); gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); })";

std::string redFs(const char *color = "vec4(1.0, 0.0, 0.0, 1.0)")
{
    return std::string("#version 450\nlayout(location = 0) out vec4 c;\nvoid main() { c = ") + color + "; }\n";
}
struct TempDir : tests::TempDir
{
    TempDir() : tests::TempDir("engine_renderer") {}
};

// Dessine un triangle plein écran dans `target` (cible RenderTarget) avec `pipeline`, ciseau limité au coin bas-gauche si demandé.
void drawFullscreen(Gpu &gpu, const rd::RenderTarget &target, PipelineHandle pipeline, bool cornerOnly = false)
{
    gpu.run(
        [&](CommandEncoder &e)
        {
            e.beginRenderPass(target.passDesc());
            e.setPipeline(pipeline);
            if (cornerOnly)
            {
                e.setScissor({0, 0, 2, 2});
            }
            e.draw(3);
            e.endRenderPass();
        });
}

} // namespace

TEST_SUITE("renderer/buffer")
{
    TEST_CASE("GpuBuffer: create, update, read, resize with and without content, RAII release")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            {
                const std::vector<std::uint32_t> initial{1, 2, 3, 4};
                BufferDesc desc;
                desc.size = 16;
                desc.usage = BufferUsage::kStorage | BufferUsage::kCopySrc | BufferUsage::kCopyDst;
                desc.debugName = "buf";
                auto buffer = rd::GpuBuffer::create(*gpu.device, desc, bytesOf(initial));
                REQUIRE(buffer.has_value());
                CHECK(buffer->valid());
                CHECK(buffer->size() == 16);
                CHECK(gpu->stats().buffers == 1);

                const std::uint32_t patch = 77;
                REQUIRE(buffer->update(4, bytesOf(patch)).has_value());
                REQUIRE(buffer->resize(32, true).has_value());
                CHECK(buffer->size() == 32);
                auto data = buffer->read(0, 16);
                REQUIRE(data.has_value());
                std::uint32_t words[4];
                std::memcpy(words, data->data(), 16);
                CHECK(words[0] == 1);
                CHECK(words[1] == 77);
                CHECK(words[3] == 4);

                REQUIRE(buffer->resize(8, false).has_value());
                CHECK(buffer->size() == 8);
                CHECK(gpu->stats().buffers == 1); // l'ancien est détruit (différé)

                rd::GpuBuffer moved = std::move(*buffer);
                CHECK_FALSE(buffer->valid());
                CHECK(moved.valid());
                CHECK_FALSE(moved.update(100, bytesOf(patch)).has_value()); // hors limites
                rd::GpuBuffer empty;
                CHECK((tests::errorOf(empty.update(0, bytesOf(patch))) == ErrorCode::kInvalidArgument));
            }
            CHECK(gpu->stats().buffers == 0); // détruit à la sortie du bloc
            BufferDesc bad;
            CHECK_FALSE(rd::GpuBuffer::create(*gpu.device, bad).has_value());
            gpu.expectNoValidationErrors();
        }
    }
}

TEST_SUITE("renderer/bind-group-cache")
{
    TEST_CASE("BindGroupCache: same entries give the same group; an unused group is released after kKeepFrames frames")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            const std::array<float, 4> value{1, 2, 3, 4};
            const BufferHandle a = gpu.buffer(BufferUsage::kUniform, bytesOf(value), 0, "a");
            const BufferHandle b = gpu.buffer(BufferUsage::kUniform, bytesOf(value), 0, "b");
            const auto desc = [](BufferHandle buffer, std::uint64_t size)
            {
                return BindGroupDesc{.entries = {{.binding = 0, .type = BindingType::kUniformBuffer, .buffer = buffer, .size = size}},
                                     .debugName = "cached"};
            };
            const std::uint32_t before = gpu->stats().bindGroups;
            {
                orosmo::renderer::BindGroupCache cache;
                auto first = cache.get(*gpu.device, desc(a, 16));
                REQUIRE(first.has_value());
                auto same = cache.get(*gpu.device, desc(a, 16));
                REQUIRE(same.has_value());
                CHECK((*first == *same));
                auto other = cache.get(*gpu.device, desc(b, 16));
                REQUIRE(other.has_value());
                CHECK_FALSE((*other == *first));
                CHECK(cache.size() == 2);
                CHECK(gpu->stats().bindGroups == before + 2);
                // Refus du RHI : rendu tel quel, rien n'est gardé.
                CHECK((tests::errorOf(cache.get(*gpu.device, desc(a, 4096))) == ErrorCode::kOutOfRange));
                CHECK(cache.size() == 2);
                // `a` sert à chaque image, `b` plus jamais.
                for (std::uint64_t frame = 0; frame <= orosmo::renderer::BindGroupCache::kKeepFrames; ++frame)
                {
                    auto kept = cache.get(*gpu.device, desc(a, 16));
                    REQUIRE(kept.has_value());
                    CHECK((*kept == *first));
                    cache.frameEnded();
                }
                CHECK(cache.size() == 1);
                CHECK(gpu->stats().bindGroups == before + 1);
            }
            CHECK(gpu->stats().bindGroups == before); // le cache détruit rend ses groupes
            gpu.expectNoValidationErrors();
        }
    }
}

TEST_SUITE("renderer/texture")
{
    TEST_CASE("Texture: create with texels, filters decide the mips, upload, resize, readback, RAII release")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            {
                std::vector<std::uint8_t> px(8 * 8 * 4, 200);
                rd::TextureInfo info;
                info.width = 8;
                info.height = 8;
                info.debugName = "linear";
                auto linear = rd::Texture::create(*gpu.device, info, std::as_bytes(std::span(px)));
                REQUIRE(linear.has_value());
                CHECK(linear->mipLevels() == 4); // 8 -> 4 -> 2 -> 1
                CHECK(linear->byteSize() == 256);

                info.filter = rd::FilterMode::kNearest;
                auto nearest = rd::Texture::create(*gpu.device, info, std::as_bytes(std::span(px)));
                REQUIRE(nearest.has_value());
                CHECK(nearest->mipLevels() == 1);
                info.filter = rd::FilterMode::kLinearNoMipmaps;
                auto noMips = rd::Texture::create(*gpu.device, info);
                REQUIRE(noMips.has_value());
                CHECK(noMips->mipLevels() == 1);

                auto back = linear->readback();
                REQUIRE(back.has_value());
                CHECK(back->size() == 256);
                CHECK(static_cast<std::uint8_t>((*back)[0]) == 200);
                CHECK(rgba(gpu.pixel(linear->handle(), 0, 0, 3))[0] == 200); // le dernier mip existe et vaut la moyenne

                std::vector<std::uint8_t> wrong(10);
                CHECK((tests::errorOf(linear->upload(std::as_bytes(std::span(wrong)))) == ErrorCode::kInvalidArgument));
                std::vector<std::uint8_t> other(8 * 8 * 4, 50);
                REQUIRE(linear->upload(std::as_bytes(std::span(other))).has_value());
                CHECK(static_cast<std::uint8_t>((*linear->readback())[0]) == 50);

                REQUIRE(linear->resize(16, 4).has_value());
                CHECK(linear->width() == 16);
                CHECK(linear->height() == 4);
                CHECK(linear->mipLevels() == 5);
                CHECK(linear->readback()->size() == 16u * 4u * 4u);
                CHECK_FALSE(linear->resize(0, 4).has_value());
                CHECK(gpu->stats().textures == 3);
            }
            CHECK(gpu->stats().textures == 0);
            CHECK(gpu->stats().samplers == 0);
            gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("Texture::fromFile decodes to RGBA8 and flips vertically to match the RHI orientation")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            TempDir dir;
            rd::Image image;
            image.width = 2;
            image.height = 2;
            image.rgba = {255, 0, 0,   255, 0,   255, 0, 255,  // ligne du haut : rouge, vert
                          0,   0, 255, 255, 255, 255, 0, 255}; // ligne du bas : bleu, jaune
            REQUIRE(rd::savePng(image, dir.path / "tex.png").has_value());
            auto texture = rd::Texture::fromFile(*gpu.device, dir.path / "tex.png", rd::FilterMode::kNearest);
            REQUIRE(texture.has_value());
            auto bytes = texture->readback();
            REQUIRE(bytes.has_value());
            const auto *p = reinterpret_cast<const std::uint8_t *>(bytes->data());
            // Repère du RHI (A26) : la première ligne de la texture est le haut de l'image, comme dans le fichier.
            CHECK((p[0] == 255 && p[1] == 0 && p[2] == 0));  // première ligne lue = haut de l'image : rouge
            CHECK((p[8] == 0 && p[9] == 0 && p[10] == 255)); // puis le bas : bleu
            CHECK_FALSE(rd::Texture::fromFile(*gpu.device, dir.path / "absent.png").has_value());
            gpu.expectNoValidationErrors();
        }
    }
}

TEST_SUITE("renderer/render_target")
{
    TEST_CASE("RenderTarget: MRT + depth, pass description, pixel reads from the top-left, resize and reconfigure")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            rd::RenderTargetInfo info;
            info.size = {8, 8};
            info.colorFormats = {Format::kRGBA8Unorm, Format::kR32Uint};
            info.depthSampled = true;
            info.debugName = "scene";
            auto target = rd::RenderTarget::create(*gpu.device, info);
            REQUIRE(target.has_value());
            CHECK(target->colorCount() == 2);
            CHECK_FALSE(target->depth().isNull());
            CHECK(gpu->stats().textures == 3);

            const auto pass = target->passDesc();
            REQUIRE(pass.colors.size() == 2);
            CHECK(pass.depth.has_value());
            CHECK((pass.colors[0].load == LoadOp::kClear));

            auto vs = gpu.shader(ShaderStage::kVertex, kFullscreenVsGlsl450);
            const char *fsSource = R"(#version 450
layout(location = 0) out vec4 color;
layout(location = 1) out uint id;
void main() { color = vec4(1.0, 0.0, 0.0, 1.0); id = 9u; })";
            auto fs = gpu.shader(ShaderStage::kFragment, fsSource);
            GraphicsPipelineDesc pd;
            pd.vertex = vs;
            pd.fragment = fs;
            pd.colorTargets = {ColorTargetState{.format = Format::kRGBA8Unorm}, ColorTargetState{.format = Format::kR32Uint}};
            pd.depthFormat = Format::kD32Float;
            pd.raster.cull = CullMode::kNone;
            auto pipe = gpu->createGraphicsPipeline(pd);
            REQUIRE(pipe.has_value());
            drawFullscreen(gpu, *target, *pipe, true); // ciseau {0, 0, 2, 2} : coin HAUT gauche (repère du RHI, A26)
            // Lecture depuis le coin haut gauche : y = 0 est la ligne du haut.
            CHECK(tests::valueOf(target->readPixelRgba8(0, 0, 0)) == std::array<std::uint8_t, 4>{255, 0, 0, 255});
            CHECK(tests::valueOf(target->readPixelRgba8(0, 0, 7)) == std::array<std::uint8_t, 4>{0, 0, 0, 255});
            CHECK(tests::valueOf(target->readPixelUInt(1, 1, 1)) == 9);
            CHECK(tests::valueOf(target->readPixelUInt(1, 7, 7)) == 0);
            CHECK((tests::errorOf(target->readPixelUInt(0, 0, 0)) == ErrorCode::kInvalidArgument)); // pas R32Uint
            CHECK((tests::errorOf(target->readPixelRgba8(1, 0, 0)) == ErrorCode::kInvalidArgument));
            CHECK((tests::errorOf(target->readPixelUInt(1, 8, 0)) == ErrorCode::kOutOfRange));

            REQUIRE(target->resize(16, 4).has_value());
            CHECK(target->width() == 16);
            CHECK(target->height() == 4);
            CHECK(gpu->stats().textures == 3);          // pas de fuite : les anciens sont détruits
            REQUIRE(target->resize(16, 4).has_value()); // même taille : sans effet
            rd::RenderTargetInfo plain;
            plain.size = {4, 4};
            plain.depth = false;
            REQUIRE(target->reconfigure(plain).has_value());
            CHECK(target->colorCount() == 1);
            CHECK(target->depth().isNull());
            CHECK(gpu->stats().textures == 1);

            rd::RenderTargetInfo tooMany;
            tooMany.colorFormats.assign(gpu->capabilities().maxColorAttachments + 1, Format::kRGBA8Unorm);
            CHECK((tests::errorOf(rd::RenderTarget::create(*gpu.device, tooMany)) == ErrorCode::kOutOfRange));
            CHECK(target->valid()); // la cible précédente reste utilisable après un reconfigure échoué
            CHECK_FALSE(target->reconfigure(tooMany).has_value());
            CHECK(target->valid());
            target->reset();
            CHECK(gpu->stats().textures == 0);
            gpu.expectNoValidationErrors();
        }
    }
}

TEST_SUITE("renderer/image")
{
    TEST_CASE("readImage keeps the RHI's top-left origin; PNG round-trips; compareImages reports differences")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            TempDir dir;
            const TextureHandle color = gpu.target(Format::kRGBA8Unorm, {4, 4}, "img");
            const PipelineHandle pipe =
                gpu.pipeline(gpu.shader(ShaderStage::kVertex, kFullscreenVsGlsl450), gpu.shader(ShaderStage::kFragment, kRedFsGlsl450));
            gpu.run(
                [&](CommandEncoder &e)
                {
                    e.beginRenderPass(passOn(color, {0, 0, 1, 1}));
                    e.setPipeline(pipe);
                    e.setScissor({0, 0, 2, 2}); // coin haut gauche en rouge (repère du RHI, A26)
                    e.draw(3);
                    e.endRenderPass();
                });
            auto image = rd::readImage(*gpu.device, color);
            REQUIRE(image.has_value());
            CHECK(image->width == 4);
            CHECK(image->height == 4);
            auto at = [&](int x, int y)
            {
                return std::array<std::uint8_t, 4>{image->rgba[(y * 4 + x) * 4], image->rgba[(y * 4 + x) * 4 + 1],
                                                   image->rgba[(y * 4 + x) * 4 + 2], image->rgba[(y * 4 + x) * 4 + 3]};
            };
            CHECK((at(0, 0) == std::array<std::uint8_t, 4>{255, 0, 0, 255})); // haut de l'image
            CHECK((at(0, 3) == std::array<std::uint8_t, 4>{0, 0, 255, 255})); // bas de l'image

            const fs::path png = dir.path / "out" / "shot.png";
            REQUIRE(rd::savePng(*gpu.device, color, png).has_value()); // crée le dossier
            auto loaded = rd::loadPng(png);
            REQUIRE(loaded.has_value());
            CHECK(loaded->rgba == image->rgba);

            auto same = rd::compareImages(*image, *loaded, 0);
            REQUIRE(same.has_value());
            CHECK(same->outOfTolerance == 0);
            CHECK(same->maxDelta == 0);
            rd::Image changed = *loaded;
            changed.rgba[0] = 250; // pixel (0, 0) : rouge 255 -> 250
            changed.rgba[1] = 5;
            auto diff = rd::compareImages(*image, changed, 4);
            REQUIRE(diff.has_value());
            CHECK(diff->outOfTolerance == 1);
            CHECK(diff->maxDelta == 5);
            auto tolerant = rd::compareImages(*image, changed, 5);
            CHECK(tolerant->outOfTolerance == 0);
            rd::Image small;
            small.width = 1;
            small.height = 1;
            small.rgba = {0, 0, 0, 0};
            CHECK_FALSE(rd::compareImages(*image, small, 0).has_value());
            CHECK_FALSE(rd::loadPng(dir.path / "missing.png").has_value());

            const TextureHandle wrong = gpu.target(Format::kRG16Float, {2, 2}, "rg");
            CHECK((tests::errorOf(rd::readImage(*gpu.device, wrong)) == ErrorCode::kUnsupported));
            gpu.expectNoValidationErrors();
        }
    }
}

TEST_SUITE("renderer/shader")
{
    TEST_CASE("ShaderLibrary: graphics from source, merged reflection, binding-type conflicts, errors name the stage")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            rd::ShaderLibrary library(*gpu.device);
            const std::string fs = R"(#version 450
layout(set = 1, binding = 0) uniform sampler2D albedo;
layout(push_constant) uniform Push { vec4 tint; } pc;
layout(location = 0) out vec4 c;
void main() { c = texture(albedo, vec2(0.5)) * pc.tint; })";
            auto program = library.graphicsFromSource("lit", kFullscreenVs450, fs);
            INFO((program ? std::string() : program.error().message));
            REQUIRE(program.has_value());
            CHECK_FALSE((*program)->isCompute());
            CHECK_FALSE((*program)->vertex().isNull());
            CHECK_FALSE((*program)->fragment().isNull());
            CHECK((*program)->reflection().pushConstantSize == 16);
            REQUIRE((*program)->reflection().bindings.size() == 1);
            CHECK((*program)->reflection().bindings[0].name == "albedo");
            CHECK(library.programCount() == 1);

            auto broken = library.graphicsFromSource("broken", kFullscreenVs450, "#version 450\nvoid main() { nonsense }\n");
            REQUIRE_FALSE(broken.has_value());
            CHECK(broken.error().message.find("broken.frag") != std::string::npos);

            const std::string vsBinding =
                "#version 450\nlayout(set = 0, binding = 0, std140) uniform U { vec4 v; } u;\nvoid main() { gl_Position = u.v; }\n";
            const std::string fsBinding = "#version 450\nlayout(set = 0, binding = 0) uniform sampler2D t;\nlayout(location = 0) out vec4 "
                                          "c;\nvoid main() { c = texture(t, vec2(0)); }\n";
            auto conflict = library.graphicsFromSource("conflict", vsBinding, fsBinding);
            REQUIRE_FALSE(conflict.has_value());
            CHECK(conflict.error().message.find("different type") != std::string::npos);
            gpu.expectNoValidationErrors();
            program->reset();
            CHECK(gpu->stats().shaders == 0); // les étages sont détruits avec le programme
        }
    }

    TEST_CASE(
        "ShaderLibrary + PipelineCache: files, hot reload bumps the revision and the cache rebuilds; a broken edit keeps the old shader")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            TempDir dir;
            dir.write("full.vert", kFullscreenVs450);
            dir.write("c.frag", redFs());
            rd::ShaderLibrary library(*gpu.device, {.cacheDirectory = dir.path / "cache", .includeRoots = {dir.path}});
            auto program = library.loadGraphics(dir.path / "full.vert", dir.path / "c.frag");
            INFO((program ? std::string() : program.error().message));
            REQUIRE(program.has_value());
            CHECK((*program)->revision() == 1);
            CHECK(library.pollHotReload() == 0);

            rd::PipelineCache cache(*gpu.device);
            rd::RenderTarget target =
                tests::valueOf(rd::RenderTarget::create(*gpu.device, {.size = {4, 4}, .depth = false, .debugName = "t"}));
            rd::GraphicsState state;
            state.raster.cull = CullMode::kNone;
            auto first = cache.graphics(**program, state);
            REQUIRE(first.has_value());
            REQUIRE(cache.graphics(**program, state).has_value());
            CHECK(cache.hits() == 1);
            CHECK(cache.misses() == 1);
            drawFullscreen(gpu, target, *first);
            CHECK(tests::valueOf(target.readPixelRgba8(0, 1, 1)) == std::array<std::uint8_t, 4>{255, 0, 0, 255});

            dir.write("c.frag", redFs("vec4(0.0, 1.0, 0.0, 1.0)")); // rechargement à chaud : devient vert
            CHECK(library.pollHotReload() == 1);
            CHECK((*program)->revision() == 2);
            auto second = cache.graphics(**program, state);
            REQUIRE(second.has_value());
            CHECK(cache.misses() == 2);
            CHECK(cache.size() == 1); // le pipeline de la révision 1 a été détruit
            drawFullscreen(gpu, target, *second);
            CHECK(tests::valueOf(target.readPixelRgba8(0, 1, 1)) == std::array<std::uint8_t, 4>{0, 255, 0, 255});

            dir.write("c.frag", "#version 450\nvoid main() { nonsense }\n"); // édition cassée
            CHECK(library.pollHotReload() == 0);
            REQUIRE(library.lastError().has_value());
            CHECK((*program)->revision() == 2); // inchangé
            REQUIRE(cache.graphics(**program, state).has_value());
            CHECK(cache.hits() >= 2);
            drawFullscreen(gpu, target, tests::valueOf(cache.graphics(**program, state)));
            CHECK(tests::valueOf(target.readPixelRgba8(0, 1, 1)) ==
                  std::array<std::uint8_t, 4>{0, 255, 0, 255}); // l'ancien shader tourne encore

            dir.write("c.frag", redFs("vec4(0.0, 0.0, 1.0, 1.0)")); // corrigé : bleu
            CHECK(library.pollHotReload() == 2);                    // après un échec, tous les étages sont recompilés et installés ensemble
            CHECK_FALSE(library.lastError().has_value());
            drawFullscreen(gpu, target, tests::valueOf(cache.graphics(**program, state)));
            CHECK(tests::valueOf(target.readPixelRgba8(0, 1, 1)) == std::array<std::uint8_t, 4>{0, 0, 255, 255});

            // Autre état fixe => autre pipeline ; clear invalide les handles.
            rd::GraphicsState blended = state;
            blended.colorTargets[0].blend.enabled = true;
            auto other = cache.graphics(**program, blended);
            REQUIRE(other.has_value());
            CHECK(*other != *cache.graphics(**program, state));
            CHECK(cache.size() == 2);
            cache.clear();
            CHECK(cache.size() == 0);
            CHECK(gpu->stats().pipelines == 0);

            // Une seconde bibliothèque sur le même dossier de cache relit le SPIR-V depuis le disque.
            dir.write("c.frag", redFs());
            rd::ShaderLibrary again(*gpu.device, {.cacheDirectory = dir.path / "cache", .includeRoots = {dir.path}});
            REQUIRE(again.loadGraphics(dir.path / "full.vert", dir.path / "c.frag").has_value());
            CHECK(again.cache().diskHits() >= 1);
            gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("PipelineCache: programs of two libraries never share an identifier, so never a pipeline (G99)")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            rd::ShaderLibrary first(*gpu.device);
            rd::ShaderLibrary second(*gpu.device);
            auto red = first.graphicsFromSource("same-name", kFullscreenVs450, redFs());
            auto green = second.graphicsFromSource("same-name", kFullscreenVs450, redFs("vec4(0.0, 1.0, 0.0, 1.0)"));
            REQUIRE(red.has_value());
            REQUIRE(green.has_value());
            CHECK((*red)->id() != (*green)->id());
            rd::PipelineCache cache(*gpu.device);
            rd::GraphicsState state;
            state.raster.cull = CullMode::kNone;
            auto a = cache.graphics(**red, state);
            auto b = cache.graphics(**green, state);
            REQUIRE(a.has_value());
            REQUIRE(b.has_value());
            CHECK(*a != *b);
            rd::RenderTarget target =
                tests::valueOf(rd::RenderTarget::create(*gpu.device, {.size = {4, 4}, .depth = false, .debugName = "t"}));
            drawFullscreen(gpu, target, *b);
            CHECK(tests::valueOf(target.readPixelRgba8(0, 1, 1)) == std::array<std::uint8_t, 4>{0, 255, 0, 255});
            gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("PipelineCache keeps the last usable pipeline when a reloaded revision does not link (G99)")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            TempDir dir;
            const std::string head = "#version 450\nvoid place() { vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2); "
                                     "gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); }\n";
            dir.write("v.vert", head + "layout(location = 0) out vec4 tint;\nvoid main() { place(); tint = vec4(1.0, 0.0, 0.0, 1.0); }\n");
            dir.write("f.frag",
                      "#version 450\nlayout(location = 0) in vec4 tint;\nlayout(location = 0) out vec4 c;\nvoid main() { c = tint; }\n");
            rd::ShaderLibrary library(*gpu.device, {.cacheDirectory = {}, .includeRoots = {dir.path}});
            auto program = library.loadGraphics(dir.path / "v.vert", dir.path / "f.frag");
            REQUIRE(program.has_value());
            rd::PipelineCache cache(*gpu.device);
            rd::GraphicsState state;
            state.raster.cull = CullMode::kNone;
            auto first = cache.graphics(**program, state);
            REQUIRE(first.has_value());

            // Chaque étage compile seul, mais l'interface ne correspond plus (vec3 contre vec4) : l'édition de liens échoue.
            dir.write("v.vert", head + "layout(location = 0) out vec3 tint;\nvoid main() { place(); tint = vec3(0.0, 1.0, 0.0); }\n");
            CHECK(library.pollHotReload() == 1);
            CHECK((*program)->revision() == 2);
            auto kept = cache.graphics(**program, state);
            REQUIRE(kept.has_value()); // pas d'erreur pour l'appelant : l'ancien pipeline continue
            CHECK(*kept == *first);
            REQUIRE(cache.lastError().has_value());
            const std::size_t misses = cache.misses();
            CHECK(cache.graphics(**program, state).has_value());
            CHECK(cache.misses() == misses); // la révision qui ne se lie pas n'est pas retentée à chaque image
            rd::RenderTarget target =
                tests::valueOf(rd::RenderTarget::create(*gpu.device, {.size = {4, 4}, .depth = false, .debugName = "t"}));
            drawFullscreen(gpu, target, *kept);
            CHECK(tests::valueOf(target.readPixelRgba8(0, 1, 1)) == std::array<std::uint8_t, 4>{255, 0, 0, 255});
        }
    }

    TEST_CASE("ShaderLibrary validates the stages changed in one poll together (both switch a binding from UBO to texture) (G99)")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            TempDir dir;
            const std::string place = "void place() { vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2); gl_Position = vec4(p * "
                                      "2.0 - 1.0, 0.0, 1.0); }\n";
            dir.write("v.vert", "#version 450\nlayout(set = 0, binding = 0) uniform U { vec4 k; } u;\n" + place +
                                    "void main() { place(); gl_Position.w += u.k.w * 0.0; }\n");
            dir.write("f.frag", "#version 450\nlayout(set = 0, binding = 0) uniform U { vec4 k; } u;\nlayout(location = 0) out vec4 "
                                "c;\nvoid main() { c = u.k; }\n");
            rd::ShaderLibrary library(*gpu.device, {.cacheDirectory = {}, .includeRoots = {dir.path}});
            auto program = library.loadGraphics(dir.path / "v.vert", dir.path / "f.frag");
            REQUIRE(program.has_value());
            dir.write("v.vert", "#version 450\nlayout(set = 0, binding = 0) uniform sampler2D u;\n" + place +
                                    "void main() { place(); gl_Position.w += textureLod(u, vec2(0.5), 0.0).w * 0.0; }\n");
            dir.write("f.frag", "#version 450\nlayout(set = 0, binding = 0) uniform sampler2D u;\nlayout(location = 0) out vec4 c;\nvoid "
                                "main() { c = texture(u, vec2(0.5)); }\n");
            CHECK(library.pollHotReload() == 2); // ensemble : chacun seul aurait été refusé contre l'ancien étage opposé
            CHECK((*program)->revision() == 2);
            CHECK_FALSE(library.lastError().has_value());
            REQUIRE((*program)->reflection().bindings.size() == 1);
            CHECK(((*program)->reflection().bindings[0].type == BindingType::kSampledTexture));
            gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("ShaderLibrary: a stage that fails to compile keeps the whole program; fixing it reinstalls every stage together")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            TempDir dir;
            const std::string place = "void place() { vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2); gl_Position = vec4(p * "
                                      "2.0 - 1.0, 0.0, 1.0); }\n";
            const std::string uboVs = "#version 450\nlayout(set = 0, binding = 0) uniform U { vec4 k; } u;\n" + place +
                                      "void main() { place(); gl_Position.w += u.k.w * 0.0; }\n";
            const std::string uboFs = "#version 450\nlayout(set = 0, binding = 0) uniform U { vec4 k; } u;\nlayout(location = 0) out vec4 "
                                      "c;\nvoid main() { c = u.k; }\n";
            const std::string texVs = "#version 450\nlayout(set = 0, binding = 0) uniform sampler2D u;\n" + place +
                                      "void main() { place(); gl_Position.w += textureLod(u, vec2(0.5), 0.0).w * 0.0; }\n";
            const std::string texFs = "#version 450\nlayout(set = 0, binding = 0) uniform sampler2D u;\nlayout(location = 0) out vec4 "
                                      "c;\nvoid main() { c = texture(u, vec2(0.5)); }\n";
            dir.write("v.vert", uboVs);
            dir.write("f.frag", uboFs);
            rd::ShaderLibrary library(*gpu.device, {.cacheDirectory = {}, .includeRoots = {dir.path}});
            auto program = library.loadGraphics(dir.path / "v.vert", dir.path / "f.frag");
            REQUIRE(program.has_value());
            const ShaderHandle oldVertex = (*program)->vertex();

            // Les deux étages passent à une texture, mais le fragment contient une faute : rien n'est installé (pas d'état mixte).
            dir.write("v.vert", texVs);
            dir.write("f.frag", "#version 450\nvoid main() { nonsense }\n");
            CHECK(library.pollHotReload() == 0);
            CHECK(library.lastError().has_value());
            CHECK((*program)->revision() == 1);
            CHECK((*program)->vertex() == oldVertex);

            // Seul le fragment est corrigé : le vertex (déjà modifié) est recompilé depuis son fichier et validé avec lui.
            dir.write("f.frag", texFs);
            CHECK(library.pollHotReload() == 2);
            CHECK_FALSE(library.lastError().has_value());
            CHECK((*program)->revision() == 2);
            REQUIRE((*program)->reflection().bindings.size() == 1);
            CHECK(((*program)->reflection().bindings[0].type == BindingType::kSampledTexture));
            gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("ShaderLibrary stops watching the files of released programs and of failed loads (G99)")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            TempDir dir;
            dir.write("full.vert", kFullscreenVs450);
            dir.write("c.frag", redFs());
            dir.write("broken.frag", "#version 450\nvoid main() { nonsense }\n");
            rd::ShaderLibrary library(*gpu.device, {.cacheDirectory = {}, .includeRoots = {dir.path}});
            auto program = library.loadGraphics(dir.path / "full.vert", dir.path / "c.frag");
            REQUIRE(program.has_value());
            CHECK(library.watchedStageCount() == 2);
            program->reset(); // libéré par son dernier propriétaire
            library.pollHotReload();
            CHECK(library.watchedStageCount() == 0);
            CHECK_FALSE(library.loadGraphics(dir.path / "full.vert", dir.path / "broken.frag").has_value());
            CHECK(library.watchedStageCount() == 0); // le vertex déjà surveillé est retiré avec l'échec
        }
    }

    TEST_CASE("ShaderLibrary: a successful reload in the same poll does not hide another program's failure (G99)")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            TempDir dir;
            dir.write("full.vert", kFullscreenVs450);
            dir.write("a.frag", redFs());
            dir.write("b.frag", redFs());
            rd::ShaderLibrary library(*gpu.device, {.cacheDirectory = {}, .includeRoots = {dir.path}});
            auto a = library.loadGraphics(dir.path / "full.vert", dir.path / "a.frag");
            auto b = library.loadGraphics(dir.path / "full.vert", dir.path / "b.frag");
            REQUIRE(a.has_value());
            REQUIRE(b.has_value());
            dir.write("a.frag", "#version 450\nvoid main() { nonsense }\n");
            dir.write("b.frag", redFs("vec4(0.0, 0.0, 1.0, 1.0)"));
            CHECK(library.pollHotReload() == 1);
            CHECK(library.lastError().has_value());
            CHECK((*b)->revision() == 2);
            CHECK((*a)->revision() == 1);
        }
    }

    TEST_CASE("FullscreenBlit::copy and compose return the encoder error for a stale destination")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            rd::ShaderLibrary library(*gpu.device);
            rd::PipelineCache cache(*gpu.device);
            auto blit = rd::FullscreenBlit::create(*gpu.device, library, cache, tests::repoRoot(__FILE__) / "shaders" / "rhi");
            REQUIRE(blit.has_value());
            const TextureHandle source = gpu.target(Format::kRGBA8Unorm, {4, 4}, "source");
            const TextureHandle stale = gpu.target(Format::kRGBA8Unorm, {4, 4}, "stale");
            gpu->destroy(stale);
            auto e = gpu->createCommandEncoder();
            CHECK(
                (tests::errorOf((*blit)->copy(*e, source, (*blit)->linearSampler(), stale, Format::kRGBA8Unorm)) == ErrorCode::kNotFound));
            CHECK_FALSE(gpu->submit(std::move(e)).has_value());
            auto f = gpu->createCommandEncoder();
            CHECK((tests::errorOf((*blit)->compose(*f, source, (*blit)->linearSampler(), stale, Format::kRGBA8Unorm)) ==
                   ErrorCode::kNotFound));
            CHECK_FALSE(gpu->submit(std::move(f)).has_value());
        }
    }

    TEST_CASE("RenderTarget refuses a depth format among the color formats and keeps its previous attachments (G99)")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            auto target = rd::RenderTarget::create(*gpu.device, {.size = {4, 4}, .depth = false, .debugName = "t"});
            REQUIRE(target.has_value());
            const TextureHandle before = target->color(0);
            rd::RenderTargetInfo info = target->info();
            info.colorFormats = {Format::kD32Float};
            auto r = target->reconfigure(info);
            REQUIRE_FALSE(r.has_value());
            CHECK((tests::errorOf(r) == ErrorCode::kInvalidArgument));
            CHECK(target->color(0) == before);
            CHECK_FALSE(rd::RenderTarget::create(*gpu.device, {.size = {4, 4},
                                                               .colorFormats = {Format::kD32Float},
                                                               .depth = false,
                                                               .depthSampled = false,
                                                               .debugName = "depth-as-color"})
                            .has_value());
        }
    }

    TEST_CASE("compute programs: loadCompute and the pipeline cache")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            TempDir dir;
            dir.write("fill.comp", R"(#version 450
layout(local_size_x = 16) in;
layout(set = 0, binding = 1, std430) buffer Out { uint data[]; };
void main() { data[gl_GlobalInvocationID.x] = 7u; })");
            rd::ShaderLibrary library(*gpu.device);
            auto program = library.loadCompute(dir.path / "fill.comp");
            INFO((program ? std::string() : program.error().message));
            REQUIRE(program.has_value());
            CHECK((*program)->isCompute());
            CHECK((*program)->reflection().localSize[0] == 16);
            rd::PipelineCache cache(*gpu.device);
            auto pipe = cache.compute(**program);
            REQUIRE(pipe.has_value());
            CHECK((tests::errorOf(cache.graphics(**program, {})) == ErrorCode::kInvalidArgument));
            const BufferHandle ssbo = gpu.buffer(BufferUsage::kStorage | BufferUsage::kCopySrc, {}, 64);
            BindGroupDesc g;
            g.entries = {{.binding = 1, .type = BindingType::kStorageBuffer, .buffer = ssbo}};
            auto group = gpu->createBindGroup(g);
            REQUIRE(group.has_value());
            gpu.run(
                [&](CommandEncoder &e)
                {
                    e.bindComputePipeline(*pipe);
                    e.setBindGroup(0, *group);
                    e.dispatch(1, 1, 1);
                });
            auto data = gpu->readBuffer(ssbo, 0, 64);
            REQUIRE(data.has_value());
            std::uint32_t words[16];
            std::memcpy(words, data->data(), 64);
            for (std::uint32_t w : words)
            {
                CHECK(w == 7);
            }
            gpu.expectNoValidationErrors();
        }
    }
}

TEST_SUITE("renderer/gpu_timer")
{
    TEST_CASE("GpuTimer measures a pass without blocking: not ready before submission, a duration afterwards")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            if (!gpu->capabilities().timestampQueries)
            {
                MESSAGE("Skipped: no timestamp queries on ", tests::backendName(backend));
                continue;
            }
            rd::GpuTimer timer(*gpu.device, "pass");
            REQUIRE(timer.valid());
            CHECK_FALSE(timer.isReady());
            CHECK_FALSE(timer.elapsed().has_value());
            const TextureHandle color = gpu.target(Format::kRGBA8Unorm, {64, 64});
            const PipelineHandle pipe =
                gpu.pipeline(gpu.shader(ShaderStage::kVertex, kFullscreenVsGlsl450), gpu.shader(ShaderStage::kFragment, kRedFsGlsl450));
            gpu.run(
                [&](CommandEncoder &e)
                {
                    timer.begin(e);
                    e.beginRenderPass(passOn(color));
                    e.setPipeline(pipe);
                    e.draw(3);
                    e.endRenderPass();
                    timer.end(e);
                });
            gpu->waitIdle(); // synchronisation explicite : plus d'attente bornée par une horloge (tests déterministes)
            const std::optional<std::chrono::nanoseconds> elapsed = timer.elapsed();
            REQUIRE(elapsed.has_value());
            CHECK(elapsed->count() >= 0);
            CHECK(timer.isReady());
            gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("G192: a reused GpuTimer is not ready again until its new measurement is done by the GPU")
    {
        // Avant (Vulkan) : la disponibilité des requêtes restait celle de la mesure précédente jusqu'à l'exécution de la remise à
        // zéro par le GPU ; la minuterie réutilisée se disait prête aussitôt réenregistrée et rendait d'anciennes valeurs.
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            if (!gpu->capabilities().timestampQueries)
            {
                MESSAGE("Skipped: no timestamp queries on ", tests::backendName(backend));
                continue;
            }
            const TextureHandle color = gpu.target(Format::kRGBA8Unorm, {64, 64});
            const PipelineHandle pipe =
                gpu.pipeline(gpu.shader(ShaderStage::kVertex, kFullscreenVsGlsl450), gpu.shader(ShaderStage::kFragment, kRedFsGlsl450));
            rd::GpuTimer timer(*gpu.device, "reused");
            auto record = [&](CommandEncoder &e)
            {
                timer.begin(e);
                e.beginRenderPass(passOn(color));
                e.setPipeline(pipe);
                e.draw(3);
                e.endRenderPass();
                timer.end(e);
            };
            gpu.run(record);
            gpu->waitIdle();
            REQUIRE(timer.isReady());

            timer.reset();
            auto encoder = gpu->createCommandEncoder();
            record(*encoder);
            CHECK_FALSE(timer.isReady()); // enregistrée, pas soumise
            REQUIRE(gpu->submit(std::move(encoder)).has_value());
            gpu->waitIdle();
            CHECK(timer.isReady());
            CHECK(timer.elapsed().has_value());
            gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("G192: a GpuTimer grows with the GPU work it brackets")
    {
        // Avant : en Vulkan, les horodatages encadrant une passe donnaient presque zéro (0,0003 ms) quelle que soit la charge.
        // Sans horloge murale (tests déterministes) : 4 dessins lourds mesurent nettement plus qu'un seul.
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            if (!gpu->capabilities().timestampQueries)
            {
                MESSAGE("Skipped: no timestamp queries on ", tests::backendName(backend));
                continue;
            }
            const TextureHandle color = gpu.target(Format::kRGBA8Unorm, {512, 512});
            const PipelineHandle pipe =
                gpu.pipeline(gpu.shader(ShaderStage::kVertex, kFullscreenVsGlsl450), gpu.shader(ShaderStage::kFragment, R"(#version 450
layout(location = 0) out vec4 outColor;
void main() { vec4 c = vec4(0.0); for (int i = 0; i < 2000; ++i) c += sin(gl_FragCoord.xyxy * float(i) * 0.001); outColor = c * 1e-4; })"));
            auto measure = [&](int draws) -> double
            {
                rd::GpuTimer timer(*gpu.device, "heavy");
                gpu.run(
                    [&](CommandEncoder &e)
                    {
                        timer.begin(e);
                        e.beginRenderPass(passOn(color));
                        e.setPipeline(pipe);
                        for (int i = 0; i < draws; ++i)
                        {
                            e.draw(3);
                        }
                        e.endRenderPass();
                        timer.end(e);
                    });
                gpu->waitIdle();
                const std::optional<std::chrono::nanoseconds> elapsed = timer.elapsed();
                REQUIRE(elapsed.has_value());
                return static_cast<double>(elapsed->count()) * 1e-6;
            };
            (void)measure(1); // mise en route (compilation du pipeline par le pilote, horloges)
            const double one = measure(1);
            const double four = measure(4);
            MESSAGE(std::string(tests::backendName(backend)), ": GPU timer 1 draw ", one, " ms, 4 draws ", four, " ms");
            CHECK(one > 0.0);
            CHECK(four > one * 2.0); // linéaire en théorie (x4) ; marge pour les horloges du GPU
            gpu.expectNoValidationErrors();
        }
    }
}

TEST_SUITE("renderer/gpu_timer/profiler")
{
    TEST_CASE("the Profiler timer provider writes into the current encoder and reports a GPU duration; without an encoder it gives no GPU "
              "timer (CPU measure)")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            if (!gpu->capabilities().timestampQueries)
            {
                MESSAGE("Skipped: no timestamp queries on ", tests::backendName(backend));
                continue;
            }
            rd::ProfilerGpuTimerFactory factory(*gpu.device);
            // Aucun encodeur lié (hors image) : pas de minuterie GPU, qui ne commencerait jamais ; le Profiler mesure sur le CPU.
            CHECK(factory.CreateTimer("idle") == nullptr);

            const TextureHandle color = gpu.target(Format::kRGBA8Unorm, {64, 64});
            const PipelineHandle pipe =
                gpu.pipeline(gpu.shader(ShaderStage::kVertex, kFullscreenVsGlsl450), gpu.shader(ShaderStage::kFragment, kRedFsGlsl450));
            auto encoder = gpu->createCommandEncoder();
            factory.setEncoder(encoder.get());
            auto timer = factory.CreateTimer("pass");
            REQUIRE(timer != nullptr);
            timer->Begin();
            encoder->beginRenderPass(passOn(color));
            encoder->setPipeline(pipe);
            encoder->draw(3);
            encoder->endRenderPass();
            timer->End();
            factory.setEncoder(nullptr);
            REQUIRE(gpu->submit(std::move(encoder)).has_value());
            gpu->waitIdle();
            REQUIRE(timer->IsReady());
            CHECK(timer->GetElapsedTime().count() >= 0);
            gpu.expectNoValidationErrors();
        }
    }
}

TEST_SUITE("renderer/gpu-timer-recycling")
{
    TEST_CASE("a finished profiler timer is recycled: the next measure reuses its query pool")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            if (!gpu->capabilities().timestampQueries)
            {
                MESSAGE("Skipped: no timestamp queries on ", tests::backendName(backend));
                continue;
            }
            rd::ProfilerGpuTimerFactory factory(*gpu.device);
            const auto poolsBefore = gpu->stats().queryPools;
            for (int frame = 0; frame < 5; ++frame)
            {
                auto encoder = gpu->createCommandEncoder();
                factory.setEncoder(encoder.get());
                auto timer = factory.CreateTimer("frame");
                REQUIRE(timer != nullptr);
                timer->Begin();
                timer->End();
                factory.setEncoder(nullptr);
                REQUIRE(gpu->submit(std::move(encoder)).has_value());
                gpu->waitIdle();
                REQUIRE(timer->IsReady());
            } // chaque minuterie terminée retourne au fournisseur
            CHECK(factory.recycledCount() == 1);
            CHECK(gpu->stats().queryPools == poolsBefore + 1); // une seule pool pour les cinq mesures

            auto encoder = gpu->createCommandEncoder();
            factory.setEncoder(encoder.get());
            auto abandoned = factory.CreateTimer("never ended"); // reprend la minuterie recyclée
            factory.setEncoder(nullptr);
            REQUIRE(abandoned != nullptr);
            CHECK(factory.recycledCount() == 0);
            abandoned.reset(); // jamais mesurée : détruite, pas recyclée
            CHECK(factory.recycledCount() == 0);
            REQUIRE(gpu->submit(std::move(encoder)).has_value());
            gpu.expectNoValidationErrors();
        }
    }
}
