// The sound card : plays what the mixer renders (miniaudio). A machine without one gets an error, never a silent substitute :
// the caller then moves the mixer on itself (`Mixer::advance`).
#pragma once

#include <orosmo/audio/mixer.hpp>
#include <orosmo/core/error.hpp>

#include <memory>

namespace orosmo::audio
{

class Device
{
  public:
    // kUnsupported : no usable playback device.
    static core::Result<std::unique_ptr<Device>> open(std::shared_ptr<Mixer> mixer);
    ~Device();
    Device(const Device &) = delete;
    Device &operator=(const Device &) = delete;

    bool running() const noexcept; // false once the system has stopped it (card removed...)

  private:
    struct Impl;
    explicit Device(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace orosmo::audio
