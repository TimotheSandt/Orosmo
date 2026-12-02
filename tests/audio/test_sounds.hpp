// Sounds made and measured by the tests : no file is kept in the repository.
#pragma once

#include <orosmo/audio/mixer.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <vector>

namespace tests
{

// A 16 bit WAV file from interleaved samples.
inline void writeWav(const std::filesystem::path &path, const std::vector<float> &samples, std::uint16_t channels, std::uint32_t rate)
{
    std::ofstream out(path, std::ios::binary);
    const auto put = [&out](std::uint32_t value, int bytes)
    {
        for (int i = 0; i < bytes; ++i)
            out.put(static_cast<char>((value >> (8 * i)) & 0xFFu));
    };
    const auto data = static_cast<std::uint32_t>(samples.size() * 2);
    out << "RIFF";
    put(36 + data, 4);
    out << "WAVEfmt ";
    put(16, 4);
    put(1, 2); // PCM
    put(channels, 2);
    put(rate, 4);
    put(rate * channels * 2, 4);
    put(channels * 2u, 2);
    put(16, 2);
    out << "data";
    put(data, 4);
    for (const float s : samples)
        put(static_cast<std::uint16_t>(static_cast<std::int16_t>(std::lround(std::clamp(s, -1.0f, 1.0f) * 32767.0f))), 2);
}

// A mono file at the rate of the mixer : always the same value.
inline void writeConstantWav(const std::filesystem::path &path, float value, std::size_t frames = 4800)
{
    writeWav(path, std::vector<float>(frames, value), 1, 48000);
}

// The next `frames` of the mixer, left and right interleaved.
inline std::vector<float> rendered(orosmo::audio::Mixer &mixer, std::size_t frames)
{
    std::vector<float> out(frames * 2);
    mixer.render(out);
    return out;
}

inline float rms(std::span<const float> samples)
{
    double sum = 0.0;
    for (const float s : samples)
        sum += static_cast<double>(s) * s;
    return samples.empty() ? 0.0f : static_cast<float>(std::sqrt(sum / static_cast<double>(samples.size())));
}

} // namespace tests
