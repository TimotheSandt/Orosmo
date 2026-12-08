#include <orosmo/audio/clip.hpp>

#include <miniaudio.h>

#include <algorithm>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>

// From stb_vorbis (vorbis_impl.c) : the number of frames, or a negative value ; `output` is to be freed with `free`.
extern "C" int stb_vorbis_decode_memory(const unsigned char *mem, int len, int *channels, int *sample_rate, short **output);

namespace orosmo::audio
{
namespace
{

core::Result<std::shared_ptr<const Clip>> refused(std::string_view name, const std::string &why)
{
    return core::makeError(core::ErrorCode::kParse, "sound " + std::string(name) + ": " + why);
}

core::Result<std::shared_ptr<const Clip>> decodeVorbis(std::span<const std::byte> file, std::string_view name)
{
    if (file.size() > static_cast<std::size_t>(INT_MAX))
        return refused(name, "too large");
    int channels = 0;
    int rate = 0;
    short *decoded = nullptr;
    const int frames = stb_vorbis_decode_memory(reinterpret_cast<const unsigned char *>(file.data()), static_cast<int>(file.size()),
                                                &channels, &rate, &decoded);
    const std::unique_ptr<short, void (*)(void *)> owned(decoded, std::free);
    if (frames <= 0 || channels <= 0 || rate <= 0)
        return refused(name, "not a readable Ogg Vorbis file");
    auto clip = std::make_shared<Clip>();
    clip->channels = channels > 1 ? 2u : 1u;
    // To float, to one or two channels, to the rate of the mixer.
    const ma_uint64 in = static_cast<ma_uint64>(frames);
    const auto inChannels = static_cast<ma_uint32>(channels);
    const ma_uint64 expected = ma_convert_frames(nullptr, 0, ma_format_f32, clip->channels, kSampleRate, decoded, in, ma_format_s16,
                                                 inChannels, static_cast<ma_uint32>(rate));
    if (expected == 0)
        return refused(name, "cannot be converted");
    clip->samples.resize(static_cast<std::size_t>(expected) * clip->channels);
    const ma_uint64 written = ma_convert_frames(clip->samples.data(), expected, ma_format_f32, clip->channels, kSampleRate, decoded, in,
                                                ma_format_s16, inChannels, static_cast<ma_uint32>(rate));
    clip->samples.resize(static_cast<std::size_t>(written) * clip->channels);
    if (clip->samples.empty())
        return refused(name, "empty");
    return std::shared_ptr<const Clip>(std::move(clip));
}

} // namespace

core::Result<std::shared_ptr<const Clip>> decodeClip(std::span<const std::byte> file, std::string_view name)
{
    if (file.size() >= 4 && std::memcmp(file.data(), "OggS", 4) == 0)
        return decodeVorbis(file, name);
    if (file.empty())
        return refused(name, "empty file");
    // Channels 0 : those of the file ; above two, asked again as stereo.
    for (ma_uint32 wanted : {0u, 2u})
    {
        ma_decoder_config config = ma_decoder_config_init(ma_format_f32, wanted, kSampleRate);
        ma_uint64 frames = 0;
        void *decoded = nullptr;
        if (ma_decode_memory(file.data(), file.size(), &config, &frames, &decoded) != MA_SUCCESS)
            return refused(name, "not a readable WAV, MP3, FLAC or Ogg Vorbis file");
        const auto release = [](void *pointer) { ma_free(pointer, nullptr); };
        const std::unique_ptr<void, decltype(release)> owned(decoded, release);
        if (config.channels > 2)
            continue;
        if (frames == 0 || config.channels == 0)
            return refused(name, "empty");
        auto clip = std::make_shared<Clip>();
        clip->channels = config.channels;
        const float *samples = static_cast<const float *>(decoded);
        clip->samples.assign(samples, samples + static_cast<std::size_t>(frames) * config.channels);
        return std::shared_ptr<const Clip>(std::move(clip));
    }
    return refused(name, "too many channels");
}

core::Result<std::shared_ptr<const Clip>> loadClip(const std::filesystem::path &path)
{
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    const std::string name = path.string();
    if (!stream)
        return core::makeError(core::ErrorCode::kIo, "sound " + name + ": cannot be opened");
    const std::streamoff size = stream.tellg();
    if (size < 0)
        return core::makeError(core::ErrorCode::kIo, "sound " + name + ": cannot be read");
    std::vector<std::byte> bytes(static_cast<std::size_t>(size));
    stream.seekg(0);
    if (!bytes.empty() && !stream.read(reinterpret_cast<char *>(bytes.data()), size))
        return core::makeError(core::ErrorCode::kIo, "sound " + name + ": cannot be read");
    return decodeClip(bytes, name);
}

} // namespace orosmo::audio
