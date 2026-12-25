// The mixer : the sounds being played, their volumes, their place around the listener and what muffles them. It produces stereo
// samples (`render`) for a device, or for a test ; without either, `advance` lets the sounds go on in silence. Every function
// may be called from any thread (one lock).
#pragma once

#include <orosmo/audio/clip.hpp>
#include <orosmo/core/math_types.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace orosmo::audio
{

// The volumes of the whole game. `Master` applies to everything ; each sound goes through one of the three others, or none.
enum class Mix : std::uint8_t
{
    Master,
    Music,
    Effects,
    Voice,
};
inline constexpr std::size_t kMixCount = 4;

// What stands between a sound and the listener.
struct Occlusion
{
    float transmission = 1.0f; // share of the sound that goes through
    float muffle = 0.0f;       // share of the treble taken away
    bool operator==(const Occlusion &) const = default;
};

struct Listener
{
    core::DVec3 position{0.0};
    core::Vec3 forward{0.0f, 0.0f, -1.0f};
    core::Vec3 up{0.0f, 1.0f, 0.0f};
};

struct PlayDesc
{
    Mix mix = Mix::Effects;
    std::string category{};  // a category created before ; it then decides the mix
    std::uint64_t owner = 0; // whose sound it is (0 : nobody's), for `setOwnerVolume`
    float volume = 1.0f;
    bool loop = false;
    float fadeIn = 0.0f; // seconds
    // A place in the world : attenuated and panned from the listener. Without one, played as it is.
    std::optional<core::DVec3> position{};
    float distance = 2.0f; // full volume up to there (metres), then halved each time the distance doubles
    float range = 0.0f;    // silent beyond (0 : no limit)
    Occlusion occlusion{};
};

class Mixer
{
  public:
    using Id = std::uint64_t; // never 0, never reused

    static constexpr std::size_t kRampFrames = 480; // a change of volume or of place is spread over 10 ms : no click
    static constexpr float kMuffleCutoff = 800.0f;  // Hz : what is above is the treble

    Mixer() = default;
    Mixer(const Mixer &) = delete;
    Mixer &operator=(const Mixer &) = delete;

    // 0 when there is nothing to play.
    Id play(std::shared_ptr<const Clip> clip, const PlayDesc &desc = {});
    bool alive(Id id) const; // playing or paused ; false once over, stopped or unknown
    void stop(Id id);
    void stopAll();
    void clear(); // everything gone at once, categories and volumes kept
    void fadeOut(Id id, float seconds);
    void stopAfter(Id id, float seconds); // of what is still to be played
    void setPaused(Id id, bool paused);
    bool paused(Id id) const;
    void setVolume(Id id, float volume);
    float volume(Id id) const;
    void setPosition(Id id, const core::DVec3 &position); // of a sound that has a place
    void setOcclusion(Id id, const Occlusion &occlusion);
    Occlusion occlusion(Id id) const;
    std::vector<Id> ids() const; // the living ones, oldest first

    void setListener(const Listener &listener);
    Listener listener() const;

    // A category with its own volume under `parent`. Again with the same name : the parent changes, the volume stays.
    void createCategory(std::string_view name, Mix parent);
    std::optional<Mix> categoryParent(std::string_view name) const;
    void setVolume(Mix mix, float volume); // 0 to 4, 1 : as recorded
    float volume(Mix mix) const;
    bool setCategoryVolume(std::string_view name, float volume); // false : no such category
    float categoryVolume(std::string_view name) const;           // 0 : no such category
    void setOwnerVolume(std::uint64_t owner, float volume);
    void forgetOwner(std::uint64_t owner);

    // Fills `stereo` (left, right, left...) and moves the sounds on by as much.
    void render(std::span<float> stereo);
    // Moves the sounds on without producing anything (no device).
    void advance(double seconds);

  private:
    struct Voice
    {
        Id id = 0;
        std::shared_ptr<const Clip> clip;
        PlayDesc desc;
        std::size_t cursor = 0;
        double fade = 1.0;       // in double : the step of a long fade is below what a float next to 1 can hold
        double fadeStep = 0.0;   // per frame
        std::int64_t limit = -1; // frames left (-1 : no limit)
        bool paused = false;
        bool releasing = false;                         // stopped : brought to silence over the next block, then gone
        bool started = false;                           // rendered at least once
        float left = 0.0f, right = 0.0f, muffle = 0.0f; // reached at the end of the last block
        std::array<float, 2> low{};
    };
    struct Category
    {
        Mix parent = Mix::Effects;
        float volume = 1.0f;
    };

    Voice *find(Id id);
    const Voice *find(Id id) const;
    void renderLocked(std::span<float> stereo);
    void mix(Voice &voice, std::span<float> stereo);

    mutable std::mutex mutex_;
    std::vector<Voice> voices_;
    std::map<std::string, Category, std::less<>> categories_;
    std::map<std::uint64_t, float> owners_;
    std::array<float, kMixCount> volumes_{1.0f, 1.0f, 1.0f, 1.0f};
    Listener listener_;
    Id next_ = 1;
    std::vector<float> scratch_;
    double owed_ = 0.0; // fraction of a frame left by `advance`
};

} // namespace orosmo::audio
