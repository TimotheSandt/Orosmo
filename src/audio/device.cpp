#include <orosmo/audio/device.hpp>

#include <miniaudio.h>

#include <span>
#include <string>
#include <utility>

namespace orosmo::audio
{

struct Device::Impl
{
    std::shared_ptr<Mixer> mixer;
    ma_device device{};
    bool opened = false;
    ~Impl()
    {
        if (opened)
            ma_device_uninit(&device); // stops the callback before `mixer` goes
    }
};

namespace
{
void fill(ma_device *device, void *output, const void *, ma_uint32 frames)
{
    static_cast<Mixer *>(device->pUserData)->render(std::span(static_cast<float *>(output), static_cast<std::size_t>(frames) * 2));
}
} // namespace

Device::Device(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Device::~Device() = default;

core::Result<std::unique_ptr<Device>> Device::open(std::shared_ptr<Mixer> mixer)
{
    if (!mixer)
        return core::makeError(core::ErrorCode::kInvalidArgument, "audio device: no mixer");
    auto impl = std::make_unique<Impl>();
    impl->mixer = std::move(mixer);
    ma_device_config config = ma_device_config_init(ma_device_type_playback);
    config.playback.format = ma_format_f32;
    config.playback.channels = 2;
    config.sampleRate = kSampleRate;
    config.dataCallback = fill;
    config.pUserData = impl->mixer.get();
    if (const ma_result result = ma_device_init(nullptr, &config, &impl->device); result != MA_SUCCESS)
        return core::makeError(core::ErrorCode::kUnsupported, std::string("audio device: ") + ma_result_description(result));
    impl->opened = true;
    // The "null" backend of miniaudio plays to nowhere : no device, said as such.
    if (impl->device.pContext->backend == ma_backend_null)
        return core::makeError(core::ErrorCode::kUnsupported, "audio device: none on this machine");
    if (const ma_result result = ma_device_start(&impl->device); result != MA_SUCCESS)
        return core::makeError(core::ErrorCode::kUnsupported, std::string("audio device: ") + ma_result_description(result));
    return std::unique_ptr<Device>(new Device(std::move(impl)));
}

bool Device::running() const noexcept
{
    const ma_device_state state = ma_device_get_state(&impl_->device);
    return state == ma_device_state_started || state == ma_device_state_starting;
}

} // namespace orosmo::audio
