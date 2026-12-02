// A sound decoded in memory, at the rate of the mixer. Formats : WAV, MP3, FLAC (miniaudio) and Ogg Vorbis (stb_vorbis).
#pragma once

#include <orosmo/core/error.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace orosmo::audio
{

inline constexpr std::uint32_t kSampleRate = 48000; // of every clip, of the mixer and of the device

struct Clip
{
    std::vector<float> samples; // interleaved, -1 to 1
    std::uint32_t channels = 1; // 1 or 2

    std::size_t frames() const noexcept { return channels != 0 ? samples.size() / channels : 0; }
    double seconds() const noexcept { return static_cast<double>(frames()) / kSampleRate; }
};

// `name` is used in the messages. kParse : not a sound of a known format, or an empty one. More than two channels : mixed to two.
core::Result<std::shared_ptr<const Clip>> decodeClip(std::span<const std::byte> file, std::string_view name);
// Reads and decodes a whole file ; kIo when it cannot be read.
core::Result<std::shared_ptr<const Clip>> loadClip(const std::filesystem::path &path);

} // namespace orosmo::audio
