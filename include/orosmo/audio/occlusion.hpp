// Obstacles between a sound and the listener : they muffle, they do not echo. A few rays from the source to around the listener
// are tried against simplified shapes ; `OcclusionWorker` does it on its own thread, from a copy of the places.
#pragma once

#include <orosmo/audio/mixer.hpp>
#include <orosmo/core/math_types.hpp>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <thread>
#include <vector>

namespace orosmo::audio
{

// Triangles of an obstacle, in the space of its object.
struct AcousticMesh
{
    std::vector<core::Vec3> vertices;
    std::vector<std::uint32_t> indices; // by three
};

enum class OccluderShape : std::uint8_t
{
    Box,    // the box `centre` +- `halfExtents`
    Sphere, // the ellipsoid that fills that box
    Mesh,
};

struct Occluder
{
    std::uint64_t owner = 0; // its sounds are not muffled by itself
    OccluderShape shape = OccluderShape::Box;
    core::DVec3 position{0.0}; // of the object in the world
    core::DMat3 linear{1.0};   // its rotation and scale
    core::Vec3 centre{0.0f};   // in the space of the object
    core::Vec3 halfExtents{0.5f};
    std::shared_ptr<const AcousticMesh> mesh{};
    float transmission = 0.5f; // share of the sound that goes through
    float muffle = 0.0f;       // share of the treble taken away
};

// Whether the segment from `from` to `to` meets the obstacle.
bool crosses(const Occluder &occluder, const core::DVec3 &from, const core::DVec3 &to);
// What is left of a sound at `source` for a listener at `listener` : the mean of a few rays, so that going round a corner is
// gradual. Each obstacle crossed multiplies. Those of `owner` (not 0) do not count.
Occlusion occlusionBetween(const core::DVec3 &source, const core::DVec3 &listener, std::span<const Occluder> occluders,
                           std::uint64_t owner = 0);

// A copy of the places, taken by the game.
struct OcclusionScene
{
    struct Source
    {
        Mixer::Id id = 0;
        core::DVec3 position{0.0};
        std::uint64_t owner = 0;
    };
    core::DVec3 listener{0.0};
    std::vector<Occluder> occluders;
    std::vector<Source> sources;
};

// Computes on its own thread, a few tens of times per second at most, and tells the mixer. Only the last scene given counts.
class OcclusionWorker
{
  public:
    explicit OcclusionWorker(std::shared_ptr<Mixer> mixer, double perSecond = 30.0);
    ~OcclusionWorker();
    OcclusionWorker(const OcclusionWorker &) = delete;
    OcclusionWorker &operator=(const OcclusionWorker &) = delete;

    void submit(OcclusionScene scene);
    std::uint64_t computed() const noexcept { return computed_.load(); } // scenes done since the start

  private:
    void run();

    std::shared_ptr<Mixer> mixer_;
    double interval_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::optional<OcclusionScene> pending_;
    bool stop_ = false;
    std::atomic<std::uint64_t> computed_{0};
    std::thread thread_; // last : started once the rest exists
};

} // namespace orosmo::audio
