// M10 bis L15 : mémoire comptée par le RHI (Device::memoryStats) et commandes comptées (DeviceStats::drawCalls, dispatches), sur
// chaque backend disponible. Les octets d'une ressource entrent à sa création et sortent à sa libération réelle (après les images
// en vol) ; tout détruit, le compte revient à celui du périphérique vide. M10 bis L20 : pic du total (`MemoryStats::peakTotalBytes`).
#include <doctest/doctest.h>

#include "rhi/gpu_fixture.hpp"
#include "support/result_support.hpp"

#include <orosmo/rhi/device.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace
{

std::uint64_t bytesOf(const MemoryStats &stats, MemoryCategory category) { return stats[category].bytes; }

// Assez d'images présentées pour que toute ressource détruite avant soit libérée.
void drainReleases(Gpu &gpu)
{
    for (std::uint32_t i = 0; i <= gpu->framesInFlight() + 1; ++i)
    {
        REQUIRE(gpu->beginFrame().has_value());
        REQUIRE(gpu->present().has_value());
    }
}

} // namespace

TEST_SUITE("rhi/memory")
{
    TEST_CASE("M10bis-L15 textureBytes counts every mip level, cube face, array layer, 3D slice and compressed block")
    {
        TextureDesc desc;
        desc.format = Format::kRGBA8Unorm;
        desc.size = {64, 32, 1};
        CHECK(textureBytes(desc) == 64u * 32u * 4u);
        desc.mipLevels = 0; // chaîne complète : 64x32, 32x16, 16x8, 8x4, 4x2, 2x1, 1x1
        CHECK(textureBytes(desc) == 4u * (2048u + 512u + 128u + 32u + 8u + 2u + 1u));
        desc.mipLevels = 2;
        CHECK(textureBytes(desc) == 4u * (2048u + 512u));
        desc.mipLevels = 99; // borné à la chaîne complète
        CHECK(textureBytes(desc) == 4u * (2048u + 512u + 128u + 32u + 8u + 2u + 1u));

        TextureDesc cube;
        cube.dimension = TextureDimension::kCube;
        cube.format = Format::kRGBA16Float;
        cube.size = {16, 16, 1};
        cube.layers = 1; // forcé à 6
        CHECK(textureBytes(cube) == 6u * 16u * 16u * 8u);

        TextureDesc array;
        array.dimension = TextureDimension::k2DArray;
        array.format = Format::kD32Float;
        array.size = {8, 8, 1};
        array.layers = 4;
        CHECK(textureBytes(array) == 4u * 8u * 8u * 4u);

        TextureDesc volume;
        volume.dimension = TextureDimension::k3D;
        volume.format = Format::kR8Unorm;
        volume.size = {8, 8, 4};
        volume.mipLevels = 0; // 8x8x4, 4x4x2, 2x2x1, 1x1x1
        CHECK(textureBytes(volume) == 256u + 32u + 4u + 1u);

        TextureDesc bc7;
        bc7.format = Format::kBC7Unorm;
        bc7.size = {10, 6, 1}; // 3 x 2 blocs de 16 octets
        CHECK(textureBytes(bc7) == 6u * 16u);
    }

    TEST_CASE("M10bis-L15 memory categories have stable names, and MemoryStats sums them")
    {
        CHECK(std::string(toString(MemoryCategory::kBuffer)) == "buffer");
        CHECK(std::string(toString(MemoryCategory::kTexture)) == "texture");
        CHECK(std::string(toString(MemoryCategory::kRenderTarget)) == "renderTarget");
        CHECK(std::string(toString(MemoryCategory::kStaging)) == "staging");
        CHECK(std::string(toString(MemoryCategory::kAccelerationStructure)) == "accelerationStructure");
        MemoryStats stats;
        stats.categories[0] = {100, 2, 150};
        stats.categories[3] = {20, 1, 20};
        CHECK(stats.totalBytes() == 120);
        CHECK(stats.totalAllocations() == 3);
        CHECK(stats[MemoryCategory::kStaging].bytes == 20);
    }
}

TEST_SUITE("rhi/backend/memory")
{
    TEST_CASE("M10bis-L15 memory accounting: buffers, textures and render targets counted by category, back to the empty device "
              "once destroyed and released")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend, {64, 32});
            REQUIRE(gpu.device);
            const bool vulkan = backend == Backend::kVulkan;
            const MemoryStats empty = gpu->memoryStats();
            // Périphérique vide : rien d'autre que l'image de fond hors écran (une cible de rendu de 64 x 32 en RGBA8).
            CHECK(bytesOf(empty, MemoryCategory::kBuffer) == 0);
            CHECK(bytesOf(empty, MemoryCategory::kTexture) == 0);
            CHECK(empty[MemoryCategory::kRenderTarget].allocations == 1);
            CHECK(bytesOf(empty, MemoryCategory::kRenderTarget) >= 64u * 32u * 4u);
            CHECK(bytesOf(empty, MemoryCategory::kAccelerationStructure) == 0);

            const BufferHandle vertices = gpu.buffer(BufferUsage::kVertex | BufferUsage::kCopyDst, {}, 1000);
            BufferDesc uploadDesc;
            uploadDesc.size = 256;
            uploadDesc.usage = BufferUsage::kUniform;
            uploadDesc.memory = MemoryKind::kUpload;
            uploadDesc.debugName = "l15.upload";
            auto upload = gpu->createBuffer(uploadDesc);
            REQUIRE(upload.has_value());

            TextureDesc sampled;
            sampled.format = Format::kRGBA8Unorm;
            sampled.size = {64, 64, 1};
            sampled.mipLevels = 0;
            sampled.usage = TextureUsage::kSampled | TextureUsage::kCopyDst;
            sampled.debugName = "l15.sampled";
            auto texture = gpu->createTexture(sampled);
            REQUIRE(texture.has_value());
            TextureDesc colorDesc;
            colorDesc.format = Format::kRGBA16Float;
            colorDesc.size = {32, 32, 1};
            colorDesc.usage = TextureUsage::kRenderTarget | TextureUsage::kSampled;
            colorDesc.debugName = "l15.color";
            auto color = gpu->createTexture(colorDesc);
            REQUIRE(color.has_value());
            TextureDesc depthDesc = colorDesc;
            depthDesc.format = Format::kD32Float;
            depthDesc.debugName = "l15.depth";
            auto depth = gpu->createTexture(depthDesc);
            REQUIRE(depth.has_value());

            const MemoryStats live = gpu->memoryStats();
            CHECK(live[MemoryCategory::kBuffer].allocations == 2);
            CHECK(live[MemoryCategory::kTexture].allocations == 1);
            CHECK(live[MemoryCategory::kRenderTarget].allocations == 3);
            const std::uint64_t bufferBytes = bytesOf(live, MemoryCategory::kBuffer);
            const std::uint64_t textureBytesLive = bytesOf(live, MemoryCategory::kTexture);
            const std::uint64_t targetBytes = bytesOf(live, MemoryCategory::kRenderTarget) - bytesOf(empty, MemoryCategory::kRenderTarget);
            if (vulkan)
            {
                // Taille des allocations VMA : au moins les données, alignement compris.
                CHECK(bufferBytes >= 1256u);
                CHECK(textureBytesLive >= textureBytes(sampled));
                CHECK(targetBytes >= textureBytes(colorDesc) + textureBytes(depthDesc));
            }
            else
            {
                // OpenGL : la taille des données, exactement.
                CHECK(bufferBytes == 1256u);
                CHECK(textureBytesLive == textureBytes(sampled));
                CHECK(targetBytes == textureBytes(colorDesc) + textureBytes(depthDesc));
                CHECK(bytesOf(live, MemoryCategory::kStaging) == 0); // le pilote OpenGL gère ses transferts
            }
            CHECK(live.totalBytes() == bufferBytes + textureBytesLive + bytesOf(live, MemoryCategory::kRenderTarget) +
                                           bytesOf(live, MemoryCategory::kStaging));
            CHECK(live[MemoryCategory::kBuffer].peakBytes >= bufferBytes);

            // Un envoi de texels : Vulkan passe par ses tampons de transfert (catégorie staging), gardés pour les envois suivants.
            std::vector<std::byte> texels(64u * 64u * 4u, std::byte{0x7f});
            TextureCopy region;
            region.size = {64, 64, 1};
            REQUIRE(gpu->updateTexture(*texture, region, texels).has_value());
            REQUIRE(gpu->beginFrame().has_value());
            REQUIRE(gpu->present().has_value());
            if (vulkan)
            {
                CHECK(gpu->memoryStats()[MemoryCategory::kStaging].peakBytes >= texels.size());
            }

            // Détruites : encore comptées tant qu'elles attendent leur libération, plus du tout ensuite.
            REQUIRE(gpu->beginFrame().has_value());
            gpu->destroy(vertices);
            gpu->destroy(*upload);
            gpu->destroy(*texture);
            gpu->destroy(*color);
            gpu->destroy(*depth);
            CHECK(gpu->stats().pendingDestruction == 5);
            CHECK(bytesOf(gpu->memoryStats(), MemoryCategory::kBuffer) == bufferBytes);
            REQUIRE(gpu->present().has_value());
            drainReleases(gpu);
            CHECK(gpu->stats().pendingDestruction == 0);
            const MemoryStats after = gpu->memoryStats();
            CHECK(bytesOf(after, MemoryCategory::kBuffer) == 0);
            CHECK(after[MemoryCategory::kBuffer].allocations == 0);
            CHECK(bytesOf(after, MemoryCategory::kTexture) == 0);
            CHECK(after[MemoryCategory::kTexture].allocations == 0);
            CHECK(bytesOf(after, MemoryCategory::kRenderTarget) == bytesOf(empty, MemoryCategory::kRenderTarget));
            CHECK(after[MemoryCategory::kRenderTarget].allocations == 1);
            CHECK(after[MemoryCategory::kBuffer].peakBytes >= bufferBytes); // le plus haut niveau reste
            gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("M10bis-L20 peak of the total: the highest total reached, not the sum of the category peaks; it stays after the release")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend, {32, 32});
            REQUIRE(gpu.device);
            const MemoryStats empty = gpu->memoryStats();
            CHECK(empty.peakTotalBytes >= empty.totalBytes());

            // Un tampon, libéré, puis une texture : les deux n'ont jamais existé ensemble.
            const BufferHandle buffer = gpu.buffer(BufferUsage::kVertex | BufferUsage::kCopyDst, {}, 64u * 1024u);
            const MemoryStats withBuffer = gpu->memoryStats();
            CHECK(withBuffer.peakTotalBytes >= withBuffer.totalBytes());
            CHECK(withBuffer.totalBytes() > empty.totalBytes());
            REQUIRE(gpu->beginFrame().has_value());
            gpu->destroy(buffer);
            REQUIRE(gpu->present().has_value());
            drainReleases(gpu);
            const MemoryStats released = gpu->memoryStats();
            CHECK(bytesOf(released, MemoryCategory::kBuffer) == 0);
            CHECK(released.peakTotalBytes >= withBuffer.totalBytes()); // le plus haut total reste
            CHECK(released.peakTotalBytes > released.totalBytes());

            TextureDesc desc;
            desc.format = Format::kRGBA8Unorm;
            desc.size = {64, 64, 1};
            desc.usage = TextureUsage::kSampled | TextureUsage::kCopyDst;
            desc.debugName = "l20.texture";
            auto texture = gpu->createTexture(desc);
            REQUIRE(texture.has_value());
            const MemoryStats withTexture = gpu->memoryStats();
            CHECK(withTexture.peakTotalBytes >= withTexture.totalBytes());
            CHECK(withTexture.peakTotalBytes >= withBuffer.totalBytes());
            std::uint64_t sumOfPeaks = 0;
            for (const MemoryCategoryStats &category : withTexture.categories)
            {
                sumOfPeaks += category.peakBytes;
            }
            // Le pic du tampon et celui de la texture ne tombent pas au même moment : leur somme dépasse le plus haut total atteint.
            CHECK(withTexture[MemoryCategory::kBuffer].peakBytes >= 64u * 1024u);
            CHECK(withTexture[MemoryCategory::kTexture].peakBytes >= textureBytes(desc));
            CHECK(sumOfPeaks > withTexture.peakTotalBytes);
            MESSAGE(std::string(toString(backend)), ": total ", withTexture.totalBytes(), " B, peak of the total ",
                    withTexture.peakTotalBytes, " B, sum of the category peaks ", sumOfPeaks, " B");
            gpu->destroy(*texture);
            drainReleases(gpu);
            gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("M10bis-L15 memory accounting follows the offscreen backbuffer through a resize")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend, {16, 16});
            REQUIRE(gpu.device);
            const std::uint64_t small = gpu->memoryStats()[MemoryCategory::kRenderTarget].bytes;
            REQUIRE(gpu->resize({128, 64}).has_value());
            drainReleases(gpu);
            const MemoryStats resized = gpu->memoryStats();
            CHECK(resized[MemoryCategory::kRenderTarget].allocations == 1);
            CHECK(resized[MemoryCategory::kRenderTarget].bytes >= 128u * 64u * 4u);
            CHECK(resized[MemoryCategory::kRenderTarget].bytes > small);
            if (backend == Backend::kOpenGL)
            {
                CHECK(resized[MemoryCategory::kRenderTarget].bytes == 128u * 64u * 4u);
            }
            gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("M10bis-L15 memory budgets: heaps are read from the driver only when Capabilities::memoryBudget says so")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            const MemoryStats stats = gpu->memoryStats();
            if (backend == Backend::kOpenGL)
            {
                CHECK_FALSE(gpu->capabilities().memoryBudget);
            }
            if (!gpu->capabilities().memoryBudget)
            {
                CHECK(stats.heaps.empty());
                MESSAGE("no memory budget on ", std::string(tests::backendName(backend)));
                continue;
            }
            REQUIRE_FALSE(stats.heaps.empty());
            bool deviceLocal = false;
            std::uint64_t usage = 0;
            for (const MemoryHeapBudget &heap : stats.heaps)
            {
                CHECK(heap.size > 0);
                CHECK(heap.budget > 0);
                deviceLocal = deviceLocal || heap.deviceLocal;
                usage += heap.usage;
            }
            CHECK(deviceLocal);
            CHECK(usage > 0); // au moins l'image de fond
            gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("M10bis-L15 command counters: draws (indirect ones count their commands) and dispatches added by submit")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend, {16, 16});
            REQUIRE(gpu.device);
            const DeviceStats before = gpu->stats();
            const TextureHandle target = gpu.target(Format::kRGBA8Unorm, {16, 16}, "l15.target");
            const PipelineHandle pipeline =
                gpu.pipeline(gpu.shader(ShaderStage::kVertex, kFullscreenVsGlsl450), gpu.shader(ShaderStage::kFragment, kRedFsGlsl450));
            std::vector<DrawIndirectCommand> commands(4, DrawIndirectCommand{3, 1, 0, 0});
            const BufferHandle args = gpu.buffer(BufferUsage::kIndirect, bytesOf(commands));
            auto encoder = gpu->createCommandEncoder();
            RenderPassDesc pass;
            ColorAttachment attachment;
            attachment.texture = target;
            pass.colors.push_back(attachment);
            encoder->beginRenderPass(pass);
            encoder->setPipeline(pipeline);
            encoder->draw(3);
            encoder->draw(3);
            encoder->drawIndirect(args, 0, 4);
            encoder->endRenderPass();
            CHECK(encoder->counters().drawCalls == 6);
            CHECK(encoder->counters().dispatches == 0);
            CHECK(gpu->stats().drawCalls == before.drawCalls); // pas encore soumis
            REQUIRE(gpu->submit(std::move(encoder)).has_value());
            CHECK(gpu->stats().drawCalls == before.drawCalls + 6);
            CHECK(gpu->stats().dispatches == before.dispatches);
            REQUIRE(gpu->beginFrame().has_value());
            REQUIRE(gpu->present().has_value());
            gpu.expectNoValidationErrors();
        }
    }
}
