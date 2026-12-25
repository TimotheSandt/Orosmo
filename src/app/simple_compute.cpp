// API-42 : compute shaders in the simple API (orosmo/app/simple_compute.hpp). The commands of a picture (`write`, `run`, `read`)
// are kept in the order of the calls and recorded on the encoder of the picture in `Application::onRender`, after the scene's
// own compute (skinning) and before the passes of the scene, which `endFrame` plays afterwards on the same encoder. The RHI puts
// the barriers. A `read` copies into a buffer the CPU can read, delivered `framesInFlight + 1` pictures later (at the start of a
// picture, `deliverComputeReads`), when `beginFrame` has waited for the picture of the copy : `Device::readBuffer` does not wait
// then. Effects : a render feature (`EffectFeature`) whose passes read the picture of the scene and write it again. Height planes :
// a custom draw in the pass of the scene (`SceneRenderer::drawCustom`), programs `shaders/rhi/simple_height.vert` / `.frag`.
// Rule 4 : no graphics call here, only the RHI and the renderer.
#include <orosmo/app/simple.hpp>

#include <orosmo/app/render_components.hpp>
#include <orosmo/core/log.hpp>
#include <orosmo/core/system.hpp>
#include <orosmo/renderer/culling.hpp>
#include <orosmo/renderer/gpu_buffer.hpp>
#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/material.hpp>
#include <orosmo/renderer/mesh.hpp>
#include <orosmo/renderer/pipeline_cache.hpp>
#include <orosmo/renderer/render_context.hpp>
#include <orosmo/renderer/render_feature.hpp>
#include <orosmo/renderer/scene_renderer.hpp>
#include <orosmo/renderer/shader_library.hpp>
#include <orosmo/renderer/texture.hpp>
#include <orosmo/rhi/device.hpp>
#include <orosmo/scene/transform.hpp>
#include <orosmo/scene/world.hpp>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <set>
#include <system_error>

namespace oro
{

namespace app = orosmo::app;
namespace core = orosmo::core;
namespace rd = orosmo::renderer;
namespace rhi = orosmo::rhi;
namespace scn = orosmo::scene;
namespace fs = std::filesystem;

namespace detail
{

struct GpuBufferState
{
    ComputeHub *hub = nullptr; // null : freed (its scene was left, or the game detached)
    std::uint64_t owner = 0;   // serial of the scene or monitor that made it
    rd::GpuBuffer buffer;
    std::size_t elementSize = 0;
    std::size_t count = 0;
    bool said = false; // "used after its scene" logged once
};

struct GpuImageState
{
    ComputeHub *hub = nullptr;
    std::uint64_t owner = 0;
    std::shared_ptr<rd::Texture> texture; // the same object for the life of the image : `swap` exchanges what is inside
    GpuFormat format = GpuFormat::RGBA8;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint64_t version = 0; // one more at each swap : the materials that show it are rebuilt
    bool said = false;
};

struct Bound
{
    std::shared_ptr<GpuBufferState> buffer;
    std::shared_ptr<GpuImageState> image;
};

struct ComputeState
{
    ComputeHub *hub = nullptr;
    std::uint64_t owner = 0;
    std::string path; // as given
    fs::path file;    // found ; empty when not found
    std::vector<rd::Define> defines;
    std::shared_ptr<rd::ShaderProgram> program; // null : not compiled (`error`)
    std::string error;
    bool failed = false;           // to compile again when the file changes (debug)
    fs::file_time_type failedAt{}; // the date of the file that failed
    std::map<std::uint32_t, Bound> bindings;
    std::vector<std::byte> raw; // `params`
    std::vector<ParamValue> named;
    std::set<std::string, std::less<>> said; // messages already logged
    // Effects (`addEffect`) : one program per format of the picture of the scene.
    bool effect = false;
    bool removed = false;
    std::map<rhi::Format, std::shared_ptr<rd::ShaderProgram>> variants;
};

namespace
{

constexpr std::uint32_t kSlots = rhi::kLowBindingsPerGroup; // set 0 only, slots 0 to 7
constexpr std::uint32_t kMaxPlaneResolution = 1024;
constexpr std::uint32_t kPlaneTile = 16; // cells per side of a tile of a height plane (simple_height.vert, kTile)
constexpr std::size_t kMaxCachedGroups = 512;

rhi::Format rhiFormat(GpuFormat format) noexcept
{
    switch (format)
    {
        case GpuFormat::R32F:
            return rhi::Format::kR32Float;
        case GpuFormat::RG32F:
            return rhi::Format::kRG32Float;
        case GpuFormat::RGBA16F:
            return rhi::Format::kRGBA16Float;
        case GpuFormat::RGBA8:
            return rhi::Format::kRGBA8Unorm;
        case GpuFormat::R32UI:
            return rhi::Format::kR32Uint;
    }
    return rhi::Format::kRGBA8Unorm;
}

const char *formatName(GpuFormat format) noexcept
{
    switch (format)
    {
        case GpuFormat::R32F:
            return "R32F";
        case GpuFormat::RG32F:
            return "RG32F";
        case GpuFormat::RGBA16F:
            return "RGBA16F";
        case GpuFormat::RGBA8:
            return "RGBA8";
        case GpuFormat::R32UI:
            return "R32UI";
    }
    return "?";
}

// Texels of 32 bits per channel, and integers, are read texel by texel : not every card filters them.
bool filtered(GpuFormat format) noexcept { return format == GpuFormat::RGBA16F || format == GpuFormat::RGBA8; }

std::uint32_t groupsFor(std::uint32_t size, std::uint32_t local) noexcept
{
    const std::uint32_t l = std::max(local, 1u);
    return size / l + (size % l != 0 ? 1u : 0u);
}

// API-26 : the same folder as the shader cache of the application (application.cpp, `shaderCacheDirectory`).
fs::path shaderCacheDirectory(const app::ApplicationSettings &settings)
{
    if (!settings.shaderCache)
        return {};
    if (!settings.shaderCacheDirectory.empty())
        return settings.shaderCacheDirectory;
    if (const char *dir = std::getenv("OROSMO_SHADER_CACHE_DIR"); dir != nullptr && *dir != '\0')
        return fs::path(dir);
    const fs::path base = orosmo::core::system::userDataDirectory();
    return base.empty() ? base : base / "Orosmo" / "shader_cache";
}

void putScalar(std::byte *at, rhi::ScalarKind kind, double value)
{
    switch (kind)
    {
        case rhi::ScalarKind::kFloat:
        {
            const float v = static_cast<float>(value);
            std::memcpy(at, &v, 4);
            break;
        }
        case rhi::ScalarKind::kInt:
        {
            const auto v = static_cast<std::int32_t>(std::clamp(value, -2147483648.0, 2147483647.0));
            std::memcpy(at, &v, 4);
            break;
        }
        case rhi::ScalarKind::kUint:
        {
            const auto v = static_cast<std::uint32_t>(std::clamp(value, 0.0, 4294967295.0));
            std::memcpy(at, &v, 4);
            break;
        }
        case rhi::ScalarKind::kBool:
        {
            const std::uint32_t v = value != 0.0 ? 1u : 0u;
            std::memcpy(at, &v, 4);
            break;
        }
        case rhi::ScalarKind::kOther:
            break;
    }
}

} // namespace

// What a picture asks of the GPU, in the order of the calls.
struct Command
{
    enum class Kind : std::uint8_t
    {
        Run,
        WriteBuffer,
        WriteImage,
        ReadBuffer,
        ReadImage,
    };
    Kind kind = Kind::Run;
    std::uint64_t owner = 0;
    // Run
    std::shared_ptr<rd::ShaderProgram> program;
    std::vector<rhi::BindGroupEntry> entries;
    std::vector<std::byte> push;
    std::array<std::uint32_t, 3> groups{1, 1, 1};
    // Write : `staging` holds the bytes ; read : `staging` receives them
    rhi::BufferHandle staging;
    rhi::BufferHandle buffer;
    rhi::TextureHandle texture;
    std::uint64_t offset = 0;
    std::uint64_t size = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::function<void(std::span<const std::byte>)> callback;
};

struct PendingRead
{
    std::uint64_t owner = 0;
    rhi::BufferHandle readback;
    std::uint64_t size = 0;
    std::uint64_t frame = 0; // the picture whose encoder copied it
    std::function<void(std::span<const std::byte>)> callback;
};

class ComputeHub
{
  public:
    ComputeHub(Game &game, app::Application &application)
        : game_(game), app_(application), device_(application.device()), debug_(game.build() == GameBuild::Debug)
    {
        rd::ShaderLibraryConfig config;
        config.cacheDirectory = shaderCacheDirectory(application.settings());
        config.includeRoots = {game.assetDirectory(), application.renderContext().shaderDirectory()};
        library_ = std::make_unique<rd::ShaderLibrary>(device_, std::move(config));
        pipelines_ = std::make_unique<rd::PipelineCache>(device_);
    }
    ~ComputeHub() { releaseAll(); }
    ComputeHub(const ComputeHub &) = delete;
    ComputeHub &operator=(const ComputeHub &) = delete;

    Game &game() noexcept { return game_; }
    bool allowed(const char *call) { return game_.allowedOnThread(call); } // a friend of Game
    app::Application &application() noexcept { return app_; }
    rhi::Device &device() noexcept { return device_; }

    // Logs `message` once per `key` of `state` (a program, an effect) ; `said` null : every time.
    static void say(std::set<std::string, std::less<>> *said, const std::string &key, const std::string &message)
    {
        if (said != nullptr && !said->insert(key).second)
            return;
        LOG_ERROR(1, message);
    }

    // ── Making ──
    std::shared_ptr<ComputeState> makeCompute(std::uint64_t owner, const std::string &path, const std::vector<rd::Define> &defines,
                                              bool effect)
    {
        auto state = std::make_shared<ComputeState>();
        state->hub = this;
        state->owner = owner;
        state->path = path;
        state->defines = defines;
        state->effect = effect;
        state->file = find(path);
        if (state->file.empty())
        {
            state->error = path + ": file not found (looked in " + game_.assetDirectory().generic_string() + ")";
            state->failed = true;
            LOG_ERROR(1, std::string(effect ? "addEffect " : "compute ") + state->error);
        }
        else
            load(*state);
        computes_.push_back(state);
        if (effect)
        {
            effects_.push_back(state);
            ensureFeature();
        }
        return state;
    }

    std::shared_ptr<GpuBufferState> makeBuffer(std::uint64_t owner, std::size_t elementSize, std::size_t count)
    {
        if (elementSize == 0 || count == 0 || count > std::numeric_limits<std::uint64_t>::max() / elementSize)
        {
            LOG_ERROR(1, "gpuBuffer: " + std::to_string(count) + " elements of " + std::to_string(elementSize) +
                             " bytes : refused (none, or too many)");
            return nullptr;
        }
        const std::uint64_t bytes = static_cast<std::uint64_t>(elementSize) * count;
        std::vector<std::byte> zeros(static_cast<std::size_t>(bytes), std::byte{0});
        rhi::BufferDesc desc;
        desc.size = bytes;
        desc.usage = rhi::BufferUsage::kStorage | rhi::BufferUsage::kUniform | rhi::BufferUsage::kCopySrc | rhi::BufferUsage::kCopyDst;
        desc.debugName = "oro.gpuBuffer";
        auto made = rd::GpuBuffer::create(device_, desc, zeros);
        if (!made)
        {
            LOG_ERROR(1, "gpuBuffer: " + made.error().message);
            return nullptr;
        }
        auto state = std::make_shared<GpuBufferState>();
        state->hub = this;
        state->owner = owner;
        state->buffer = std::move(*made);
        state->elementSize = elementSize;
        state->count = count;
        buffers_.push_back(state);
        return state;
    }

    std::shared_ptr<GpuImageState> makeImage(std::uint64_t owner, std::uint32_t width, std::uint32_t height, GpuFormat format)
    {
        const std::uint32_t most = device_.capabilities().maxTextureSize;
        if (width == 0 || height == 0 || width > most || height > most)
        {
            LOG_ERROR(1, "gpuImage: " + std::to_string(width) + " x " + std::to_string(height) + " refused (1 to " + std::to_string(most) +
                             " a side)");
            return nullptr;
        }
        rd::TextureInfo info;
        info.format = rhiFormat(format);
        info.width = width;
        info.height = height;
        info.filter = filtered(format) ? rd::FilterMode::kLinearNoMipmaps : rd::FilterMode::kNearest;
        info.address = rhi::AddressMode::kClampToEdge;
        info.storage = true;
        info.debugName = std::string("oro.gpuImage.") + formatName(format);
        const std::vector<std::byte> zeros(static_cast<std::size_t>(rhi::imageBytes(info.format, width, height)), std::byte{0});
        auto made = rd::Texture::create(device_, info, zeros);
        if (!made)
        {
            LOG_ERROR(1, std::string("gpuImage ") + formatName(format) + ": " + made.error().message);
            return nullptr;
        }
        auto state = std::make_shared<GpuImageState>();
        state->hub = this;
        state->owner = owner;
        state->texture = std::make_shared<rd::Texture>(std::move(*made));
        state->format = format;
        state->width = width;
        state->height = height;
        images_.push_back(state);
        return state;
    }

    // ── Commands ──
    void queue(Command command) { commands_.push_back(std::move(command)); }

    void queueRun(ComputeState &state, std::array<std::uint32_t, 3> groups, const char *call)
    {
        if (!state.program)
        {
            say(&state.said, "not compiled",
                std::string(call) + " " + state.path + ": not compiled, nothing is run" +
                    (state.error.empty() ? std::string() : " (" + state.error + ")"));
            return;
        }
        const rhi::Capabilities &caps = device_.capabilities();
        for (std::size_t i = 0; i < 3; ++i)
        {
            if (groups[i] == 0)
                return; // nothing to do
            if (caps.maxComputeWorkGroupCount[i] != 0 && groups[i] > caps.maxComputeWorkGroupCount[i])
            {
                say(&state.said, "groups",
                    std::string(call) + " " + state.path + ": " + std::to_string(groups[i]) + " groups on axis " + std::to_string(i) +
                        ", the device runs at most " + std::to_string(caps.maxComputeWorkGroupCount[i]));
                return;
            }
        }
        Command command;
        command.kind = Command::Kind::Run;
        command.owner = state.owner;
        command.program = state.program;
        command.groups = groups;
        if (!bindEntries(state, *state.program, 0, command.entries, call))
            return;
        if (!pack(state, *state.program, command.push, call))
            return;
        queue(std::move(command));
    }

    // The entries of set 0 the program declares, from the bindings of `state` ; `first` : the slots the engine gives (effects : 2).
    bool bindEntries(ComputeState &state, const rd::ShaderProgram &program, std::uint32_t first, std::vector<rhi::BindGroupEntry> &entries,
                     const char *call)
    {
        for (const rhi::ReflectedBinding &b : program.reflection().bindings)
        {
            if (b.set != 0)
            {
                say(&state.said, "set",
                    std::string(call) + " " + state.path + ": '" + b.name + "' is in set " + std::to_string(b.set) +
                        " ; the programs of the simple API use set 0 only (slots 0 to 7)");
                return false;
            }
            if (b.binding < first)
                continue; // given by the engine (effects)
            if (b.count != 1)
            {
                say(&state.said, "array",
                    std::string(call) + " " + state.path + ": '" + b.name + "' is an array of resources : not supported here");
                return false;
            }
            const auto found = state.bindings.find(b.binding);
            if (found == state.bindings.end())
            {
                say(&state.said, "missing " + std::to_string(b.binding),
                    std::string(call) + " " + state.path + ": nothing bound to slot " + std::to_string(b.binding) + " ('" + b.name +
                        "') : bind it first");
                return false;
            }
            const Bound &bound = found->second;
            rhi::BindGroupEntry entry;
            entry.binding = b.binding;
            entry.type = b.type;
            const bool buffer = b.type == rhi::BindingType::kUniformBuffer || b.type == rhi::BindingType::kStorageBuffer;
            if (buffer != (bound.buffer != nullptr))
            {
                say(&state.said, "kind " + std::to_string(b.binding),
                    std::string(call) + " " + state.path + ": slot " + std::to_string(b.binding) + " ('" + b.name + "') wants " +
                        (buffer ? "a GpuBuffer" : "a GpuImage") + ", it was given " + (buffer ? "a GpuImage" : "a GpuBuffer"));
                return false;
            }
            if (buffer)
            {
                if (bound.buffer->hub == nullptr)
                {
                    say(&state.said, "freed " + std::to_string(b.binding),
                        std::string(call) + " " + state.path + ": the buffer of slot " + std::to_string(b.binding) +
                            " was freed (its scene was left)");
                    return false;
                }
                entry.buffer = bound.buffer->buffer.handle();
            }
            else
            {
                if (bound.image->hub == nullptr)
                {
                    say(&state.said, "freed " + std::to_string(b.binding),
                        std::string(call) + " " + state.path + ": the image of slot " + std::to_string(b.binding) +
                            " was freed (its scene was left)");
                    return false;
                }
                entry.texture = bound.image->texture->handle();
                if (b.type == rhi::BindingType::kSampledTexture)
                    entry.sampler = bound.image->texture->sampler();
            }
            entries.push_back(entry);
        }
        return true;
    }

    // The push constants of `program` : `params` then the named values over it, in the types of its members.
    bool pack(ComputeState &state, const rd::ShaderProgram &program, std::vector<std::byte> &bytes, const char *call)
    {
        const rhi::ShaderReflection &r = program.reflection();
        bytes.assign(r.pushConstantSize, std::byte{0});
        if (!state.raw.empty())
        {
            if (state.raw.size() > bytes.size())
                say(&state.said, "params size",
                    std::string(call) + " " + state.path + ": params of " + std::to_string(state.raw.size()) +
                        " bytes, the push_constant block has " + std::to_string(bytes.size()) + " : the rest is dropped");
            std::memcpy(bytes.data(), state.raw.data(), std::min(bytes.size(), state.raw.size()));
        }
        for (const ParamValue &value : state.named)
        {
            const auto member = std::ranges::find(r.pushConstantMembers, value.name, &rhi::ReflectedMember::name);
            if (member == r.pushConstantMembers.end())
            {
                say(&state.said, "name " + value.name,
                    std::string(call) + " " + state.path + ": no member '" + value.name + "' in its push_constant block (set ignored)");
                continue;
            }
            if (member->kind == rhi::ScalarKind::kOther || member->arraySize != 1 || member->components > 4)
            {
                say(&state.said, "type " + value.name,
                    std::string(call) + " " + state.path + ": '" + value.name + "' is not a number or a vector : give it by `params`");
                continue;
            }
            if (member->components != value.count)
            {
                say(&state.said, "count " + value.name,
                    std::string(call) + " " + state.path + ": '" + value.name + "' has " + std::to_string(member->components) +
                        " component(s), " + std::to_string(value.count) + " given (set ignored)");
                continue;
            }
            if (member->offset + 4 * member->components > bytes.size())
                continue;
            for (std::uint32_t i = 0; i < member->components; ++i)
                putScalar(bytes.data() + member->offset + 4 * i, member->kind, value.values[i]);
        }
        (void)call;
        return true;
    }

    void queueWriteBuffer(GpuBufferState &state, std::uint64_t offset, std::span<const std::byte> bytes)
    {
        Command command;
        command.kind = Command::Kind::WriteBuffer;
        command.owner = state.owner;
        if (!stage(command, bytes, "GpuBuffer::write"))
            return;
        command.buffer = state.buffer.handle();
        command.offset = offset;
        command.size = bytes.size();
        queue(std::move(command));
    }

    void queueWriteImage(GpuImageState &state, std::span<const std::byte> bytes)
    {
        Command command;
        command.kind = Command::Kind::WriteImage;
        command.owner = state.owner;
        if (!stage(command, bytes, "GpuImage::write"))
            return;
        command.texture = state.texture->handle();
        command.width = state.width;
        command.height = state.height;
        queue(std::move(command));
    }

    void queueRead(std::uint64_t owner, rhi::BufferHandle buffer, rhi::TextureHandle texture, std::uint64_t size, std::uint32_t width,
                   std::uint32_t height, std::function<void(std::span<const std::byte>)> callback, const char *call)
    {
        rhi::BufferDesc desc;
        desc.size = size;
        desc.usage = rhi::BufferUsage::kCopyDst;
        desc.memory = rhi::MemoryKind::kReadback;
        desc.debugName = "oro.read";
        auto readback = device_.createBuffer(desc);
        if (!readback)
        {
            LOG_ERROR(1, std::string(call) + ": " + readback.error().message);
            return;
        }
        Command command;
        command.kind = texture.isNull() ? Command::Kind::ReadBuffer : Command::Kind::ReadImage;
        command.owner = owner;
        command.staging = *readback;
        command.buffer = buffer;
        command.texture = texture;
        command.size = size;
        command.width = width;
        command.height = height;
        command.callback = std::move(callback);
        queue(std::move(command));
    }

    // ── Effects ──
    std::size_t effectCount() const noexcept { return effects_.size(); }
    core::Result<> runEffect(std::size_t index, rhi::CommandEncoder &encoder, rhi::TextureHandle scene, rhi::TextureHandle result,
                             rhi::Format format, rhi::Extent2D size);

    // ── Pictures ──
    core::Result<> render(app::RenderFrame &frame);
    void flushLeftovers(); // the commands of a picture that was not drawn (window reduced) : their own submission
    bool deliver();        // start of a picture : due reads, hot reload
    void refreshShapes();
    // M10 bis L20 : the shape that showed an image with `before` shows it with `after` (its glass, `setTransmission`...).
    void followMaterial(const rd::PbrMaterial *before, const std::shared_ptr<rd::PbrMaterial> &after)
    {
        for (Shown &s : shown_)
            if (const std::shared_ptr<rd::PbrMaterial> material = s.material.lock(); material != nullptr && material.get() == before)
                s.material = after;
    }
    void dropCallbacks();
    void release(std::uint64_t owner);
    void releaseAll();

    // ── Shown by the scene ──
    struct Plane
    {
        std::uint64_t owner = 0;
        scn::Entity entity{};
        std::shared_ptr<GpuImageState> heights;
        std::shared_ptr<GpuImageState> colors;
        HeightPlane desc;
    };
    std::vector<Plane> planes_;
    struct Shown
    {
        std::uint64_t owner = 0;
        std::weak_ptr<rd::PbrMaterial> material;
        std::shared_ptr<GpuImageState> image;
        std::uint64_t version = 0;
    };
    std::vector<Shown> shown_;
    bool shapesDirty_ = false;

    void forget(std::vector<std::shared_ptr<ComputeState>> &list, const ComputeState *state)
    {
        std::erase_if(list, [&](const std::shared_ptr<ComputeState> &s) { return s.get() == state; });
    }
    void removeEffect(ComputeState &state)
    {
        state.removed = true;
        forget(effects_, &state);
    }

  private:
    fs::path find(const std::string &path) const
    {
        std::error_code ignored;
        const fs::path given(path);
        if (given.is_absolute())
            return fs::exists(given, ignored) ? given : fs::path();
        const fs::path inAssets = game_.assetDirectory() / given;
        if (fs::exists(inAssets, ignored))
            return inAssets;
        if (fs::exists(given, ignored))
            return given;
        return {};
    }

    void load(ComputeState &state)
    {
        std::vector<rd::Define> defines = state.defines;
        if (state.effect)
            defines.emplace_back("OROSMO_EFFECT_FORMAT", effectFormat(app_.scene().sceneColorFormat()));
        auto loaded = library_->loadCompute(state.file, defines);
        std::error_code ignored;
        if (!loaded)
        {
            state.error = loaded.error().message;
            state.failed = true;
            state.failedAt = fs::last_write_time(state.file, ignored);
            LOG_ERROR(1, std::string(state.effect ? "addEffect " : "compute ") + state.path + ": " + state.error);
            return;
        }
        state.program = *loaded;
        state.error.clear();
        state.failed = false;
        if (state.effect)
            state.variants[app_.scene().sceneColorFormat()] = state.program;
    }

    static const char *effectFormat(rhi::Format format) noexcept
    {
        switch (format)
        {
            case rhi::Format::kRGBA16Float:
                return "rgba16f";
            case rhi::Format::kRGBA32Float:
                return "rgba32f";
            default:
                return "rgba8";
        }
    }

    std::shared_ptr<rd::ShaderProgram> effectProgram(ComputeState &state, rhi::Format format)
    {
        if (const auto found = state.variants.find(format); found != state.variants.end())
            return found->second;
        if (state.file.empty())
            return nullptr;
        std::vector<rd::Define> defines = state.defines;
        defines.emplace_back("OROSMO_EFFECT_FORMAT", effectFormat(format));
        auto loaded = library_->loadCompute(state.file, defines);
        if (!loaded)
        {
            say(&state.said, "variant", "addEffect " + state.path + ": " + loaded.error().message);
            state.variants[format] = nullptr;
            return nullptr;
        }
        state.variants[format] = *loaded;
        return *loaded;
    }

    bool stage(Command &command, std::span<const std::byte> bytes, const char *call)
    {
        rhi::BufferDesc desc;
        desc.size = bytes.size();
        desc.usage = rhi::BufferUsage::kCopySrc;
        desc.memory = rhi::MemoryKind::kUpload;
        desc.debugName = "oro.write";
        auto staging = device_.createBuffer(desc, bytes);
        if (!staging)
        {
            LOG_ERROR(1, std::string(call) + ": " + staging.error().message);
            return false;
        }
        command.staging = *staging;
        return true;
    }

    void ensureFeature();
    rhi::BindGroupHandle groupFor(const std::vector<rhi::BindGroupEntry> &entries);
    void clearGroups()
    {
        for (const auto &[key, group] : groups_)
            device_.destroy(group);
        groups_.clear();
    }
    void execute(Command &command, rhi::CommandEncoder &encoder, std::uint64_t frame);
    void drawPlanes(app::RenderFrame &frame);
    std::shared_ptr<rd::ShaderProgram> planeProgram(bool areaLights);
    bool planeIndices(); // made once ; false : failed (logged)
    void dropCommand(Command &command)
    {
        device_.destroy(command.staging);
        command.staging = {};
    }

    Game &game_;
    app::Application &app_;
    rhi::Device &device_;
    bool debug_ = false;
    std::unique_ptr<rd::ShaderLibrary> library_;
    std::unique_ptr<rd::PipelineCache> pipelines_;
    std::vector<std::shared_ptr<GpuBufferState>> buffers_;
    std::vector<std::shared_ptr<GpuImageState>> images_;
    std::vector<std::shared_ptr<ComputeState>> computes_;
    std::vector<std::shared_ptr<ComputeState>> effects_; // in the order of `addEffect`
    std::vector<Command> commands_;
    std::vector<PendingRead> pending_;
    std::map<std::vector<std::uint64_t>, rhi::BindGroupHandle> groups_;
    rd::RenderFeature *feature_ = nullptr;
    // simple_height.vert / .frag : without, then with the calculation of area lights (loaded when a scene has one, G1463)
    std::array<std::shared_ptr<rd::ShaderProgram>, 2> planePrograms_;
    rd::GpuBuffer planeIndices_; // one tile, the same for every plane (G1463)
    bool planeFailed_ = false;
};

// ── Effects : a render feature of the scene renderer ─────────────────────────────────────────────────────────────────

namespace
{
class EffectFeature final : public rd::RenderFeature
{
  public:
    explicit EffectFeature(ComputeHub &hub) : hub_(hub) {}
    static constexpr const char *kName = "oro.effects";
    std::string name() const override { return kName; }
    bool supports(const rhi::Capabilities &capabilities) const noexcept override { return capabilities.compute; }
    bool postProcessesScene() const noexcept override { return hub_.effectCount() > 0; }
    bool leavesSceneColor() const noexcept override { return hub_.effectCount() == 0; }
    std::optional<std::uint64_t> passSignature() const override { return rd::mixPassSignature(0x0A42u, std::uint64_t{hub_.effectCount()}); }
    core::Result<> declarePasses(rd::RenderGraphBuilder &builder) override
    {
        const std::size_t count = hub_.effectCount();
        if (count == 0)
            return {};
        const rd::RgTexture scene = builder.resources().sceneColor;
        const rhi::Extent2D size = builder.resources().renderSize;
        const rhi::Format format = hub_.application().scene().sceneTarget().info().colorFormats[0];
        for (std::size_t i = 0; i < count; ++i)
        {
            const rd::RgTexture result = builder.graph().createTexture(
                "oro.effect.result." + std::to_string(i),
                {.format = format,
                 .size = size,
                 .usage = rhi::TextureUsage::kStorage | rhi::TextureUsage::kSampled | rhi::TextureUsage::kRenderTarget});
            ComputeHub *hub = &hub_;
            builder.graph()
                .addPass("oro.effect." + std::to_string(i), rd::PassType::kGeneric,
                         [hub, i, scene, result](rd::RenderPassContext &ctx) -> core::Result<>
                         {
                             const rd::RgTextureDesc &desc = ctx.desc(scene);
                             return hub->runEffect(i, ctx.encoder(), ctx.texture(scene), ctx.texture(result), desc.format, desc.size);
                         })
                .read(scene)
                .write(scene)
                .write(result);
        }
        return {};
    }

  private:
    ComputeHub &hub_;
};
} // namespace

void ComputeHub::ensureFeature()
{
    if (feature_ != nullptr)
        return;
    auto added = app_.scene().addFeature(std::make_unique<EffectFeature>(*this));
    if (!added)
    {
        LOG_ERROR(1, "addEffect: " + added.error().message);
        return;
    }
    feature_ = *added;
}

core::Result<> ComputeHub::runEffect(std::size_t index, rhi::CommandEncoder &encoder, rhi::TextureHandle scene, rhi::TextureHandle result,
                                     rhi::Format format, rhi::Extent2D size)
{
    if (index >= effects_.size())
        return {};
    ComputeState &state = *effects_[index];
    std::shared_ptr<rd::ShaderProgram> program = state.program ? effectProgram(state, format) : nullptr;
    if (!program)
        return {}; // not compiled : the picture goes on unchanged
    std::vector<rhi::BindGroupEntry> entries;
    for (const rhi::ReflectedBinding &b : program->reflection().bindings)
    {
        if (b.set == 0 && b.binding == 0 && b.type == rhi::BindingType::kSampledTexture)
            entries.push_back({.binding = 0, .type = b.type, .texture = scene, .sampler = app_.scene().blit().nearestSampler()});
        else if (b.set == 0 && b.binding == 1 && b.type == rhi::BindingType::kStorageImage)
            entries.push_back({.binding = 1, .type = b.type, .texture = result});
        else if (b.set == 0 && b.binding < 2)
        {
            say(&state.said, "effect slots",
                "addEffect " + state.path +
                    ": slot 0 is `uniform sampler2D` (the scene), slot 1 `writeonly uniform image2D` "
                    "(the result)");
            return {};
        }
    }
    const bool writes =
        std::ranges::any_of(program->reflection().bindings, [](const rhi::ReflectedBinding &b) { return b.set == 0 && b.binding == 1; });
    if (!writes)
    {
        say(&state.said, "effect result", "addEffect " + state.path + ": it writes nothing (slot 1, the result, is not declared)");
        return {};
    }
    if (!bindEntries(state, *program, 2, entries, "addEffect"))
        return {};
    std::vector<std::byte> push;
    pack(state, *program, push, "addEffect");
    auto pipeline = pipelines_->compute(*program);
    if (!pipeline)
    {
        say(&state.said, "pipeline", "addEffect " + state.path + ": " + pipeline.error().message);
        return {};
    }
    const rhi::BindGroupHandle group = groupFor(entries);
    if (group.isNull())
        return {};
    const auto local = program->reflection().localSize;
    encoder.beginDebugGroup(state.path.c_str());
    encoder.bindComputePipeline(*pipeline);
    encoder.setBindGroup(0, group);
    if (const std::uint32_t pushSize = pipelines_->pushConstantSize(*pipeline); pushSize > 0)
    {
        push.resize(pushSize, std::byte{0});
        encoder.setPushConstants(push);
    }
    encoder.dispatch(groupsFor(size.width, local[0]), groupsFor(size.height, local[1]), 1);
    encoder.endDebugGroup();
    return app_.scene().blit().copy(encoder, result, app_.scene().blit().nearestSampler(), scene, format, "oro.effect.copy");
}

rhi::BindGroupHandle ComputeHub::groupFor(const std::vector<rhi::BindGroupEntry> &entries)
{
    std::vector<std::uint64_t> key;
    key.reserve(entries.size() * 4);
    for (const rhi::BindGroupEntry &e : entries)
    {
        key.push_back((std::uint64_t{e.binding} << 8) | static_cast<std::uint64_t>(e.type));
        key.push_back((std::uint64_t{e.buffer.index} << 32) | e.buffer.generation);
        key.push_back((std::uint64_t{e.texture.index} << 32) | e.texture.generation);
        key.push_back((std::uint64_t{e.sampler.index} << 32) | e.sampler.generation);
    }
    if (const auto found = groups_.find(key); found != groups_.end())
        return found->second;
    if (groups_.size() >= kMaxCachedGroups)
        clearGroups();
    auto made = device_.createBindGroup({.entries = entries, .debugName = "oro.compute"});
    if (!made)
    {
        LOG_ERROR(1, "compute: bind group: " + made.error().message);
        return {};
    }
    groups_.emplace(std::move(key), *made);
    return *made;
}

// ── Pictures ─────────────────────────────────────────────────────────────────────────────────────────────────────────

void ComputeHub::execute(Command &command, rhi::CommandEncoder &encoder, std::uint64_t frame)
{
    switch (command.kind)
    {
        case Command::Kind::Run:
        {
            auto pipeline = pipelines_->compute(*command.program);
            if (!pipeline)
            {
                LOG_ERROR(1, "compute " + command.program->name() + ": " + pipeline.error().message);
                return;
            }
            rhi::BindGroupHandle group;
            if (!command.entries.empty())
            {
                group = groupFor(command.entries);
                if (group.isNull())
                    return;
            }
            encoder.bindComputePipeline(*pipeline);
            if (!group.isNull())
                encoder.setBindGroup(0, group);
            if (const std::uint32_t pushSize = pipelines_->pushConstantSize(*pipeline); pushSize > 0)
            {
                command.push.resize(pushSize, std::byte{0});
                encoder.setPushConstants(command.push);
            }
            encoder.dispatch(command.groups[0], command.groups[1], command.groups[2]);
            return;
        }
        case Command::Kind::WriteBuffer:
            encoder.copyBuffer(command.staging, command.buffer, {.srcOffset = 0, .dstOffset = command.offset, .size = command.size});
            dropCommand(command); // freed once the GPU is done with it (deferred destruction)
            return;
        case Command::Kind::WriteImage:
            encoder.copyBufferToTexture(command.staging, command.texture, {.size = {command.width, command.height, 1}});
            dropCommand(command);
            return;
        case Command::Kind::ReadBuffer:
        case Command::Kind::ReadImage:
            if (command.kind == Command::Kind::ReadBuffer)
                encoder.copyBuffer(command.buffer, command.staging, {.srcOffset = 0, .dstOffset = 0, .size = command.size});
            else
                encoder.copyTextureToBuffer(command.texture, command.staging, {.size = {command.width, command.height, 1}});
            pending_.push_back({.owner = command.owner,
                                .readback = std::exchange(command.staging, {}),
                                .size = command.size,
                                .frame = frame,
                                .callback = std::move(command.callback)});
            return;
    }
}

core::Result<> ComputeHub::render(app::RenderFrame &frame)
{
    if (!commands_.empty())
    {
        std::vector<Command> commands = std::exchange(commands_, {});
        frame.encoder.beginDebugGroup("oro.compute");
        for (Command &command : commands)
            execute(command, frame.encoder, app_.frameIndex());
        frame.encoder.endDebugGroup();
    }
    drawPlanes(frame);
    return {};
}

void ComputeHub::flushLeftovers()
{
    if (commands_.empty())
        return;
    std::vector<Command> commands = std::exchange(commands_, {});
    auto encoder = device_.createCommandEncoder();
    for (Command &command : commands)
        execute(command, *encoder, app_.frameIndex());
    if (auto submitted = device_.submit(std::move(encoder)); !submitted)
        LOG_ERROR(1, "compute: " + submitted.error().message);
}

bool ComputeHub::deliver()
{
    if (debug_)
    {
        // Debug and dev builds : the programs whose files changed, then those that did not compile and whose file changed since.
        library_->pollHotReload();
        for (const std::shared_ptr<ComputeState> &state : computes_)
        {
            std::error_code error;
            if (!state->failed || state->hub == nullptr)
                continue;
            if (state->file.empty())
            {
                state->file = find(state->path); // appeared since
                if (state->file.empty())
                    continue;
            }
            else if (fs::last_write_time(state->file, error) == state->failedAt || error)
                continue;
            load(*state);
            if (state->program)
            {
                state->said.clear();
                LOG_INFO(std::string(state->effect ? "addEffect " : "compute ") + state->path + ": compiled");
            }
        }
    }
    if (pending_.empty())
        return true;
    const std::uint64_t now = app_.frameIndex();
    const std::uint64_t inFlight = device_.framesInFlight();
    std::vector<PendingRead> due;
    std::erase_if(pending_,
                  [&](PendingRead &read)
                  {
                      if (now < read.frame + inFlight + 1)
                          return false;
                      due.push_back(std::move(read));
                      return true;
                  });
    for (PendingRead &read : due)
    {
        auto bytes = device_.readBuffer(read.readback, 0, read.size);
        device_.destroy(read.readback);
        if (!bytes)
        {
            LOG_ERROR(1, "read: " + bytes.error().message);
            continue;
        }
        if (read.callback)
            read.callback(*bytes);
        if (game_.app_ == nullptr || game_.compute_.get() != this) // the code detached the game
            return false;
    }
    return true;
}

void ComputeHub::refreshShapes()
{
    if (!shapesDirty_)
        return;
    shapesDirty_ = false;
    std::erase_if(shown_, [](const Shown &s) { return s.material.expired(); });
    for (Shown &s : shown_)
    {
        if (s.version == s.image->version)
            continue;
        if (const std::shared_ptr<rd::PbrMaterial> material = s.material.lock())
        {
            if (auto rebuilt = material->rebuild(app_.shadows()); !rebuilt)
                LOG_ERROR(1, "swap: the shape that shows the image: " + rebuilt.error().message);
        }
        s.version = s.image->version;
    }
}

void ComputeHub::dropCallbacks()
{
    for (Command &command : commands_)
        command.callback = nullptr; // the copy is still made (harmless), nothing is called
    for (PendingRead &read : pending_)
        read.callback = nullptr;
}

void ComputeHub::release(std::uint64_t owner)
{
    const auto mine = [owner](std::uint64_t o) { return owner == 0 || o == owner; };
    std::erase_if(commands_,
                  [&](Command &command)
                  {
                      if (!mine(command.owner))
                          return false;
                      dropCommand(command);
                      return true;
                  });
    std::erase_if(pending_,
                  [&](PendingRead &read)
                  {
                      if (!mine(read.owner))
                          return false;
                      device_.destroy(read.readback);
                      return true;
                  });
    std::erase_if(planes_, [&](const Plane &p) { return mine(p.owner); });
    std::erase_if(shown_, [&](const Shown &s) { return mine(s.owner); });
    std::erase_if(effects_, [&](const std::shared_ptr<ComputeState> &s) { return mine(s->owner); });
    std::erase_if(computes_,
                  [&](const std::shared_ptr<ComputeState> &s)
                  {
                      if (!mine(s->owner))
                          return false;
                      s->hub = nullptr;
                      s->bindings.clear();
                      s->program.reset();
                      s->variants.clear();
                      return true;
                  });
    std::erase_if(buffers_,
                  [&](const std::shared_ptr<GpuBufferState> &s)
                  {
                      if (!mine(s->owner))
                          return false;
                      s->hub = nullptr;
                      s->buffer.reset();
                      return true;
                  });
    std::erase_if(images_,
                  [&](const std::shared_ptr<GpuImageState> &s)
                  {
                      if (!mine(s->owner))
                          return false;
                      s->hub = nullptr;
                      if (s->texture)
                          s->texture->reset(); // a material that still holds it shows nothing more of it
                      return true;
                  });
    clearGroups(); // they name what was just freed
}

void ComputeHub::releaseAll()
{
    release(0);
    if (feature_ != nullptr)
    {
        app_.scene().removeFeature(EffectFeature::kName);
        feature_ = nullptr;
    }
    pipelines_->clear();
    planePrograms_ = {};
    planeIndices_.reset();
}

// ── Height planes ────────────────────────────────────────────────────────────────────────────────────────────────────

namespace
{
// The push constants of simple_height.vert / .frag (std430, 112 bytes).
struct HeightPush
{
    glm::mat4 model;
    glm::vec4 size; // x, height of 1, z, vertices per side
    glm::vec4 color;
    glm::ivec4 flags; // x : a colour image
};
static_assert(sizeof(HeightPush) == 112);
} // namespace

std::shared_ptr<rd::ShaderProgram> ComputeHub::planeProgram(bool areaLights)
{
    std::shared_ptr<rd::ShaderProgram> &program = planePrograms_[areaLights ? 1 : 0];
    if (program || planeFailed_)
        return program;
    const std::vector<rd::Define> defines =
        areaLights ? std::vector<rd::Define>{} : std::vector<rd::Define>{{rd::kNoAreaLightsDefine, "1"}};
    const fs::path dir = app_.renderContext().shaderDirectory();
    auto loaded = app_.renderContext().library().loadGraphics(dir / "simple_height.vert", dir / "simple_height.frag", defines);
    if (!loaded)
    {
        planeFailed_ = true;
        LOG_ERROR(1, "heightPlane: " + loaded.error().message);
        return nullptr;
    }
    program = *loaded;
    return program;
}

// The two triangles of each cell of one tile, row by row : a vertex is computed once for the six triangles around it.
bool ComputeHub::planeIndices()
{
    if (planeIndices_.valid())
        return true;
    std::vector<std::uint16_t> indices;
    indices.reserve(std::size_t{kPlaneTile} * kPlaneTile * 6);
    const auto at = [](std::uint32_t x, std::uint32_t z) { return static_cast<std::uint16_t>(z * (kPlaneTile + 1) + x); };
    for (std::uint32_t z = 0; z < kPlaneTile; ++z)
        for (std::uint32_t x = 0; x < kPlaneTile; ++x)
            for (const std::uint16_t i : {at(x, z), at(x, z + 1), at(x + 1, z), at(x + 1, z), at(x, z + 1), at(x + 1, z + 1)})
                indices.push_back(i);
    rhi::BufferDesc desc;
    desc.size = indices.size() * sizeof(std::uint16_t);
    desc.usage = rhi::BufferUsage::kIndex;
    desc.debugName = "oro.heightPlane.indices";
    auto made = rd::GpuBuffer::create(device_, desc, std::as_bytes(std::span(indices)));
    if (!made)
    {
        planeFailed_ = true;
        planePrograms_ = {};
        LOG_ERROR(1, "heightPlane: " + made.error().message);
        return false;
    }
    planeIndices_ = std::move(*made);
    return true;
}

void ComputeHub::drawPlanes(app::RenderFrame &frame)
{
    if (planes_.empty())
        return;
    auto info = frame.scene.sceneDrawInfo();
    if (!info)
        return;
    scn::World &world = app_.world();
    const orosmo::core::WorldPosition origin(glm::dvec3(info->cameraOrigin));
    // The view of the picture (SceneRenderer::setCamera) : far from the origin, `viewMatrix` has lost a part of the direction.
    const glm::mat4 view = frame.scene.cameraRelative() ? frame.camera.relativeViewMatrix() : frame.camera.viewMatrix();
    const rd::Frustum frustum = rd::Frustum::fromMatrix(frame.camera.projectionMatrix() * view);
    const bool areaLights = std::ranges::any_of(app_.sceneSystem().lights().lights(), [](const rd::Light &light)
                                                { return light.type == rd::LightType::kRect || light.type == rd::LightType::kDisk; });
    for (Plane &plane : planes_)
    {
        const scn::Transform *transform = world.alive(plane.entity) ? world.transform(plane.entity) : nullptr;
        if (transform == nullptr || plane.heights->hub == nullptr)
            continue;
        const glm::mat4 model = scn::relativeMatrix(*transform, origin);
        // Out of the picture : known only for heights in [0, 1] (a float image may hold anything).
        if (plane.heights->format == GpuFormat::RGBA8)
        {
            const glm::vec3 half{0.5f * std::abs(plane.desc.size.x), 0.0f, 0.5f * std::abs(plane.desc.size.z)};
            const float top = plane.desc.size.y;
            const rd::Aabb box{{-half.x, std::min(top, 0.0f), -half.z}, {half.x, std::max(top, 0.0f), half.z}};
            if (frustum.test(box.transformed(model)) == rd::CullResult::kOutside)
                continue;
        }
        const std::shared_ptr<rd::ShaderProgram> program = planeProgram(areaLights);
        if (!program || !planeIndices())
            return;
        rd::GraphicsState state;
        state.raster.cull = rhi::CullMode::kNone;
        state.depth = {true, true, rhi::CompareOp::kGreater}; // reverse-Z, as the meshes of the scene
        state.depthFormat = info->depthFormat;
        state.colorTargets.clear();
        for (std::size_t i = 0; i < info->colorFormats.size(); ++i)
        {
            rhi::ColorTargetState target;
            target.format = info->colorFormats[i];
            target.writeMask = i == 0 ? rhi::ColorWriteMask::kAll : rhi::ColorWriteMask::kNone;
            state.colorTargets.push_back(target);
        }
        state.debugName = "oro.heightPlane";
        auto pipeline = app_.renderContext().pipelines().graphics(*program, state);
        if (!pipeline)
        {
            LOG_ERROR(1, "heightPlane: " + pipeline.error().message);
            planeFailed_ = true;
            planePrograms_ = {};
            return;
        }
        const bool colored = plane.colors && plane.colors->hub != nullptr;
        const rd::Texture &heights = *plane.heights->texture;
        const rd::Texture &colors = colored ? *plane.colors->texture : heights;
        const std::vector<rhi::BindGroupEntry> entries{
            {.binding = 0, .type = rhi::BindingType::kSampledTexture, .texture = heights.handle(), .sampler = heights.sampler()},
            {.binding = 1, .type = rhi::BindingType::kSampledTexture, .texture = colors.handle(), .sampler = colors.sampler()}};
        const rhi::BindGroupHandle group = groupFor(entries);
        if (group.isNull())
            continue;
        std::uint32_t n = plane.desc.resolution != 0 ? plane.desc.resolution : std::min(plane.heights->width, kMaxPlaneResolution);
        n = std::clamp(n, 2u, kMaxPlaneResolution);
        HeightPush push{};
        push.model = model;
        push.size = {plane.desc.size.x, plane.desc.size.y, plane.desc.size.z, static_cast<float>(n)};
        push.color = {plane.desc.color.r, plane.desc.color.g, plane.desc.color.b, plane.desc.color.a};
        push.flags = {colored ? 1 : 0, 0, 0, 0};
        const std::uint32_t side = (n - 1 + kPlaneTile - 1) / kPlaneTile;
        const std::uint32_t tiles = side * side;
        const rhi::BufferHandle indices = planeIndices_.handle();
        const rhi::PipelineHandle handle = *pipeline;
        auto recorded = frame.scene.drawCustom(
            [handle, group, push, indices, tiles](rhi::CommandEncoder &e, rhi::BindGroupHandle frameGroup) -> core::Result<>
            {
                e.setPipeline(handle);
                e.setBindGroup(0, frameGroup);
                e.setBindGroup(1, group);
                e.setPushConstants(std::as_bytes(std::span(&push, 1)));
                e.setIndexBuffer(indices, rhi::IndexType::kUint16);
                e.drawIndexed(kPlaneTile * kPlaneTile * 6, tiles);
                return {};
            });
        if (!recorded)
            LOG_ERROR(1, "heightPlane: " + recorded.error().message);
    }
}

} // namespace detail

// ── Handles ──────────────────────────────────────────────────────────────────────────────────────────────────────────

namespace
{
// The state of a handle that may still be used : made, not freed, on the main thread.
template <class State> State *usable(const std::shared_ptr<State> &state, const char *call)
{
    if (!state)
    {
        LOG_ERROR(1, std::string(call) + ": an empty handle (not made, or refused when made) : nothing is done");
        return nullptr;
    }
    if (state->hub == nullptr)
    {
        if (!std::exchange(state->said, true))
            LOG_WARNING(std::string(call) + ": its scene was left (or the game detached) : nothing is done");
        return nullptr;
    }
    if (!state->hub->allowed(call))
        return nullptr;
    return state.get();
}
template <> detail::ComputeState *usable(const std::shared_ptr<detail::ComputeState> &state, const char *call)
{
    if (!state)
    {
        LOG_ERROR(1, std::string(call) + ": an empty handle (not made, or refused when made) : nothing is done");
        return nullptr;
    }
    if (state->hub == nullptr)
    {
        if (state->said.insert("left").second)
            LOG_WARNING(std::string(call) + " " + state->path + ": its scene was left (or the game detached) : nothing is done");
        return nullptr;
    }
    if (!state->hub->allowed(call))
        return nullptr;
    return state.get();
}

void bindSlot(const std::shared_ptr<detail::ComputeState> &state, std::uint32_t slot, detail::Bound bound, const char *call)
{
    detail::ComputeState *s = usable(state, call);
    if (s == nullptr)
        return;
    if (slot >= detail::kSlots || (s->effect && slot < 2))
    {
        detail::ComputeHub::say(&s->said, "slot " + std::to_string(slot),
                                std::string(call) + " " + s->path + ": slot " + std::to_string(slot) + " refused (" +
                                    (s->effect ? "2 to 7 : 0 and 1 are the picture" : "0 to 7") + ")");
        return;
    }
    if ((bound.buffer && bound.buffer->hub == nullptr) || (bound.image && bound.image->hub == nullptr) || (!bound.buffer && !bound.image))
    {
        detail::ComputeHub::say(&s->said, "bind freed " + std::to_string(slot),
                                std::string(call) + " " + s->path + ": slot " + std::to_string(slot) + " given an empty or freed resource");
        return;
    }
    s->bindings[slot] = std::move(bound);
}

void setNamed(const std::shared_ptr<detail::ComputeState> &state, std::string_view name, std::array<double, 4> values, std::uint32_t count,
              const char *call)
{
    detail::ComputeState *s = usable(state, call);
    if (s == nullptr)
        return;
    if (!std::all_of(values.begin(), values.begin() + count, [](double v) { return std::isfinite(v); }))
    {
        detail::ComputeHub::say(&s->said, "finite " + std::string(name),
                                std::string(call) + " " + s->path + ": '" + std::string(name) + "' is not a finite number");
        return;
    }
    const auto found = std::ranges::find(s->named, name, &detail::ParamValue::name);
    if (found != s->named.end())
    {
        found->values = values;
        found->count = count;
    }
    else
        s->named.push_back({std::string(name), values, count});
}

void setRaw(const std::shared_ptr<detail::ComputeState> &state, std::span<const std::byte> bytes, const char *call)
{
    if (detail::ComputeState *s = usable(state, call))
        s->raw.assign(bytes.begin(), bytes.end());
}

const std::string kNoText;
} // namespace

GpuBuffer::operator bool() const noexcept { return state_ && state_->hub != nullptr; }
std::size_t GpuBuffer::count() const noexcept { return state_ ? state_->count : 0; }
std::size_t GpuBuffer::elementSize() const noexcept { return state_ ? state_->elementSize : 0; }

void GpuBuffer::writeBytes(std::span<const std::byte> bytes, std::size_t first, const char *call) const
{
    detail::GpuBufferState *s = usable(state_, call);
    if (s == nullptr || bytes.empty())
        return;
    const std::uint64_t total = std::uint64_t{s->elementSize} * s->count;
    const std::uint64_t offset = std::uint64_t{first} * s->elementSize;
    if (first > s->count || bytes.size() > total - offset)
    {
        LOG_ERROR(1, std::string(call) + ": " + std::to_string(bytes.size()) + " bytes from element " + std::to_string(first) +
                         " do not fit in " + std::to_string(total) + " bytes : refused");
        return;
    }
    s->hub->queueWriteBuffer(*s, offset, bytes);
}

void GpuBuffer::readBytes(std::function<void(std::span<const std::byte>)> callback, const char *call) const
{
    if (detail::GpuBufferState *s = usable(state_, call))
        s->hub->queueRead(s->owner, s->buffer.handle(), {}, std::uint64_t{s->elementSize} * s->count, 0, 0, std::move(callback), call);
}

void swap(GpuBuffer &a, GpuBuffer &b)
{
    detail::GpuBufferState *x = usable(a.state_, "swap");
    detail::GpuBufferState *y = usable(b.state_, "swap");
    if (x == nullptr || y == nullptr || x == y)
        return;
    if (x->elementSize != y->elementSize || x->count != y->count)
    {
        LOG_ERROR(1, "swap: two buffers of different sizes (" + std::to_string(x->count) + " x " + std::to_string(x->elementSize) +
                         " and " + std::to_string(y->count) + " x " + std::to_string(y->elementSize) + " bytes) : refused");
        return;
    }
    std::swap(x->buffer, y->buffer);
}

GpuImage::operator bool() const noexcept { return state_ && state_->hub != nullptr; }
std::uint32_t GpuImage::width() const noexcept { return state_ ? state_->width : 0; }
std::uint32_t GpuImage::height() const noexcept { return state_ ? state_->height : 0; }
GpuFormat GpuImage::format() const noexcept { return state_ ? state_->format : GpuFormat::RGBA8; }

void GpuImage::writeBytes(std::span<const std::byte> bytes, const char *call) const
{
    detail::GpuImageState *s = usable(state_, call);
    if (s == nullptr)
        return;
    const std::uint64_t wanted = rhi::imageBytes(detail::rhiFormat(s->format), s->width, s->height);
    if (bytes.size() != wanted)
    {
        LOG_ERROR(1, std::string(call) + ": " + std::to_string(bytes.size()) + " bytes, the image has " + std::to_string(wanted) + " (" +
                         std::to_string(s->width) + " x " + std::to_string(s->height) + " " + detail::formatName(s->format) +
                         ") : refused");
        return;
    }
    s->hub->queueWriteImage(*s, bytes);
}

void GpuImage::readBytes(std::function<void(std::span<const std::byte>)> callback, const char *call) const
{
    if (detail::GpuImageState *s = usable(state_, call))
        s->hub->queueRead(s->owner, {}, s->texture->handle(), rhi::imageBytes(detail::rhiFormat(s->format), s->width, s->height), s->width,
                          s->height, std::move(callback), call);
}

void swap(GpuImage &a, GpuImage &b)
{
    detail::GpuImageState *x = usable(a.state_, "swap");
    detail::GpuImageState *y = usable(b.state_, "swap");
    if (x == nullptr || y == nullptr || x == y)
        return;
    if (x->width != y->width || x->height != y->height || x->format != y->format)
    {
        LOG_ERROR(1, "swap: two images of different sizes or formats (" + std::to_string(x->width) + " x " + std::to_string(x->height) +
                         " " + detail::formatName(x->format) + ", " + std::to_string(y->width) + " x " + std::to_string(y->height) + " " +
                         detail::formatName(y->format) + ") : refused");
        return;
    }
    std::swap(*x->texture, *y->texture); // the objects stay : materials and planes that hold them see the exchange
    ++x->version;
    ++y->version;
    x->hub->shapesDirty_ = true;
}

bool Compute::ok() const noexcept { return state_ && state_->hub != nullptr && state_->program != nullptr; }
const std::string &Compute::error() const noexcept { return state_ ? state_->error : kNoText; }
const std::string &Compute::path() const noexcept { return state_ ? state_->path : kNoText; }
std::array<std::uint32_t, 3> Compute::localSize() const noexcept
{
    return ok() ? state_->program->reflection().localSize : std::array<std::uint32_t, 3>{0, 0, 0};
}
const Compute &Compute::bind(std::uint32_t slot, const GpuBuffer &buffer) const
{
    bindSlot(state_, slot, {.buffer = buffer.state_, .image = nullptr}, "Compute::bind");
    return *this;
}
const Compute &Compute::bind(std::uint32_t slot, const GpuImage &image) const
{
    bindSlot(state_, slot, {.buffer = nullptr, .image = image.state_}, "Compute::bind");
    return *this;
}
const Compute &Compute::setValues(std::string_view name, std::array<double, 4> values, std::uint32_t count) const
{
    setNamed(state_, name, values, count, "Compute::set");
    return *this;
}
const Compute &Compute::setBytes(std::span<const std::byte> bytes) const
{
    setRaw(state_, bytes, "Compute::params");
    return *this;
}
const Compute &Compute::run(std::uint32_t groupsX, std::uint32_t groupsY, std::uint32_t groupsZ) const
{
    if (detail::ComputeState *s = usable(state_, "Compute::run"))
        s->hub->queueRun(*s, {groupsX, groupsY, groupsZ}, "Compute::run");
    return *this;
}
const Compute &Compute::runOver(std::uint32_t width, std::uint32_t height, std::uint32_t depth) const
{
    detail::ComputeState *s = usable(state_, "Compute::runOver");
    if (s == nullptr)
        return *this;
    if (!s->program)
    {
        s->hub->queueRun(*s, {1, 1, 1}, "Compute::runOver"); // says why
        return *this;
    }
    const auto local = s->program->reflection().localSize;
    s->hub->queueRun(*s, {detail::groupsFor(width, local[0]), detail::groupsFor(height, local[1]), detail::groupsFor(depth, local[2])},
                     "Compute::runOver");
    return *this;
}

bool Effect::ok() const noexcept { return state_ && state_->hub != nullptr && state_->program != nullptr && !state_->removed; }
const std::string &Effect::error() const noexcept { return state_ ? state_->error : kNoText; }
const Effect &Effect::bind(std::uint32_t slot, const GpuBuffer &buffer) const
{
    bindSlot(state_, slot, {.buffer = buffer.state_, .image = nullptr}, "Effect::bind");
    return *this;
}
const Effect &Effect::bind(std::uint32_t slot, const GpuImage &image) const
{
    bindSlot(state_, slot, {.buffer = nullptr, .image = image.state_}, "Effect::bind");
    return *this;
}
const Effect &Effect::setValues(std::string_view name, std::array<double, 4> values, std::uint32_t count) const
{
    setNamed(state_, name, values, count, "Effect::set");
    return *this;
}
const Effect &Effect::setBytes(std::span<const std::byte> bytes) const
{
    setRaw(state_, bytes, "Effect::params");
    return *this;
}
void Effect::remove() const
{
    if (state_ && state_->hub != nullptr && !state_->removed)
        state_->hub->removeEffect(*state_);
}

// ── Scene ────────────────────────────────────────────────────────────────────────────────────────────────────────────

bool Scene::computeAvailable() const
{
    const rhi::Capabilities &caps = game_->app_->device().capabilities();
    return caps.compute && caps.maxStorageBufferBindings > 0;
}

Compute Scene::compute(const std::string &path, const std::vector<std::pair<std::string, std::string>> &defines)
{
    Compute out;
    if (!allowedHere("compute"))
        return out;
    if (detail::ComputeHub *hub = game_->computeHub("compute"))
        out.state_ = hub->makeCompute(serial_, path, defines, false);
    return out;
}

GpuBuffer Scene::makeGpuBuffer(std::size_t elementSize, std::size_t count)
{
    GpuBuffer out;
    if (!allowedHere("gpuBuffer"))
        return out;
    if (detail::ComputeHub *hub = game_->computeHub("gpuBuffer"))
        out.state_ = hub->makeBuffer(serial_, elementSize, count);
    return out;
}

GpuImage Scene::gpuImage(std::uint32_t width, std::uint32_t height, GpuFormat format)
{
    GpuImage out;
    if (!allowedHere("gpuImage"))
        return out;
    if (detail::ComputeHub *hub = game_->computeHub("gpuImage"))
        out.state_ = hub->makeImage(serial_, width, height, format);
    return out;
}

Effect Scene::addEffect(const std::string &path, const std::vector<std::pair<std::string, std::string>> &defines)
{
    Effect out;
    if (!allowedHere("addEffect"))
        return out;
    if (detail::ComputeHub *hub = game_->computeHub("addEffect"))
        out.state_ = hub->makeCompute(serial_, path, defines, true);
    return out;
}

Entity Scene::heightPlane(const GpuImage &heights, const HeightPlane &plane)
{
    if (!allowedHere("heightPlane"))
        return {};
    detail::GpuImageState *image = usable(heights.state_, "heightPlane");
    if (image == nullptr)
        return {};
    const float values[] = {plane.position.x, plane.position.y, plane.position.z, plane.size.x, plane.size.y, plane.size.z};
    if (!std::all_of(std::begin(values), std::end(values), [](float v) { return std::isfinite(v); }))
    {
        LOG_ERROR(1, "heightPlane: position and size must be finite numbers : refused");
        return {};
    }
    if (image->format == GpuFormat::R32UI || (plane.colors && plane.colors.format() == GpuFormat::R32UI))
    {
        LOG_ERROR(1,
                  "heightPlane: an R32UI image is read as integers : give heights and colours as R32F, RG32F, RGBA16F or RGBA8 (refused)");
        return {};
    }
    const Entity made = placeholder(Position(plane.position), Vec3{1.0f});
    if (made.isNull())
        return made;
    detail::ComputeHub::Plane p;
    p.owner = serial_;
    p.entity = made;
    p.heights = heights.state_;
    p.colors = plane.colors.state_;
    p.desc = plane;
    image->hub->planes_.push_back(std::move(p));
    return note(made, ObjectKind::Plane);
}

// ── Game ─────────────────────────────────────────────────────────────────────────────────────────────────────────────

void Game::followShownMaterial(const rd::PbrMaterial *before, const std::shared_ptr<rd::PbrMaterial> &after)
{
    if (compute_)
        compute_->followMaterial(before, after);
}

detail::ComputeHub *Game::computeHub(const char *call)
{
    if (compute_)
        return compute_.get();
    if (app_ == nullptr)
    {
        LOG_ERROR(1, std::string(call) + ": the game is not running (call it from start() or later)");
        return nullptr;
    }
    const rhi::Capabilities &caps = app_->device().capabilities();
    if (!caps.compute || caps.maxStorageBufferBindings == 0)
    {
        LOG_ERROR(1, std::string(call) + ": this device runs no compute programs on storage buffers (" + rhi::toString(caps.backend) +
                         ", " + caps.deviceName + ") : refused");
        return nullptr;
    }
    compute_ = std::make_shared<detail::ComputeHub>(*this, *app_);
    return compute_.get();
}

void Game::startCompute()
{
    app_->onRender(
        [this](app::Application &, app::RenderFrame &frame) -> orosmo::core::Result<>
        {
            if (compute_)
                return compute_->render(frame);
            return {};
        });
}

void Game::stopCompute()
{
    if (app_ != nullptr)
        app_->onRender(nullptr);
    compute_.reset(); // frees everything left (a monitor's, a handle kept in `data<T>()`...)
}

void Game::releaseCompute(std::uint64_t owner)
{
    if (compute_)
        compute_->release(owner);
}

void Game::dropComputeCallbacks()
{
    if (compute_)
        compute_->dropCallbacks();
}

bool Game::deliverComputeReads()
{
    if (!compute_)
        return true;
    compute_->flushLeftovers();
    return compute_->deliver();
}

void Game::refreshComputeShapes()
{
    if (compute_)
        compute_->refreshShapes();
}

Entity Game::spawnImageShape(Scene &owner, int kind, const Shape &shape)
{
    detail::GpuImageState *image = usable(shape.image.state_, "shape with an image");
    if (image == nullptr)
        return {};
    if (image->format == GpuFormat::R32UI)
    {
        LOG_ERROR(1, "shape with an image: an R32UI image cannot be the colour of a shape : refused");
        return {};
    }
    const Entity entity = spawnWithTexture(owner, kind, shape, image->texture);
    if (entity.isNull())
        return entity;
    if (const app::MeshRenderer *renderer = app_->world().get(entity, app_->components().mesh))
        if (rd::Mesh *mesh = app_->mesh(renderer->mesh))
            image->hub->shown_.push_back(
                {.owner = owner.serial_, .material = mesh->material(), .image = shape.image.state_, .version = image->version});
    return entity;
}

} // namespace oro
