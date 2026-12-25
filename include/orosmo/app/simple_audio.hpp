// Sound of the simple API (`oro`) : the types. The calls are members of `Scene` and `Game` (<orosmo/app/simple.hpp>, which
// includes this file). Without a sound card (build machine, no window) everything works in silence.
#pragma once

#include <orosmo/audio/mixer.hpp>
#include <orosmo/scene/entity.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace oro
{

class Game;

// The volumes of the game : `Master` applies to everything, each sound goes through one of the others.
using Mix = orosmo::audio::Mix;

// What happens to the sounds of an object that is destroyed. For the game, an object or one sound : the most precise wins.
struct AfterDestroy
{
    bool keep = true;        // go on playing where the object was
    float maxSeconds = 0.0f; // then at most that long (0 : no limit)
};

// `playSound("step.wav", {.category = "steps", .volume = 0.5f})`. The category name is read during the call.
struct SoundOptions
{
    std::string_view category{};                // one made by `createSoundCategory` : it then decides the mix
    std::optional<Mix> mix{};                   // default : Effects (`playMusic` : Music)
    float volume = 1.0f;                        // 1 : as recorded
    std::optional<bool> loop{};                 // default : once (`playMusic` : again and again)
    float fadeIn = 0.0f;                        // seconds
    float distance = 2.0f;                      // placed sounds : full volume up to there (metres), half each time it doubles
    float range = 0.0f;                         // placed sounds : silent beyond (0 : no limit)
    std::optional<AfterDestroy> afterDestroy{}; // of `playSoundOn`
};
// `playSoundOn("engine.wav", car, Loop)`.
inline constexpr SoundOptions Loop{.loop = true};

// How much an obstacle stops : `setAcoustic(wall, Acoustic::Concrete)` or `{.transmission = 0.4f, .muffle = 0.6f}`.
struct Acoustic
{
    float transmission = 0.5f; // share of the sound that goes through, 0 to 1
    float muffle = 0.0f;       // share of the treble taken away, 0 to 1

    static const Acoustic Concrete, Wood, Glass, Cloth;
};
inline constexpr Acoustic Acoustic::Concrete{0.08f, 0.85f};
inline constexpr Acoustic Acoustic::Wood{0.3f, 0.6f};
inline constexpr Acoustic Acoustic::Glass{0.45f, 0.4f};
inline constexpr Acoustic Acoustic::Cloth{0.7f, 0.35f};

// The simplified shape of an obstacle : the box or the ball of the size of the object (or a mesh, `setAcousticShape`).
enum class AcousticShape : std::uint8_t
{
    Box,
    Sphere,
};

namespace detail
{
struct SoundState;
}

// Why a sound ended (API-31, `Sound::onEnd`).
enum class SoundEnd : std::uint8_t
{
    Finished, // played to its end by itself (a sound that loops never is)
    Stopped,  // `stop`, `fadeOut`, `stopSounds...`, cut by the `maxVoices` of a declared sound or by an `AfterDestroy`
};

// A sound being played, to keep or to forget : copies name the same one. Once over or stopped, every call does nothing.
// Main thread only, like the rest of the engine.
class Sound
{
  public:
    Sound() = default; // no sound

    bool playing() const; // still there : being played or paused
    explicit operator bool() const { return playing(); }
    void setVolume(float volume);
    float volume() const;
    void pause();
    void resume();
    bool paused() const;
    void stop();
    void fadeOut(float seconds); // lower and lower, then stopped
    std::string file() const;    // as given to `play...`
    std::string category() const;
    orosmo::scene::Entity object() const; // of `playSoundOn` (null : none, or destroyed)

    // API-31 : `code` runs once when this sound has played to its end by itself (`SoundEnd::Finished`) : not when it is stopped,
    // and never for a sound that loops. The second form runs at every end, with why. On the main thread, after `update` of the
    // scene and the monitors (before the picture is drawn), at the first picture that sees the sound over : at most one picture
    // after its last sample. Again : replaces the previous one. On an empty `Sound`, or one already seen over : nothing.
    // Dropped, never run : at a change of scene (every sound stops then, those of the monitors too), at a reload of the scenes
    // (no code of the old library is kept : set it again in `reloaded()`), at `Game::detach`. So it never runs after the scene
    // that set it is gone. Chains : `playMusic("theme.ogg", {.loop = false}).onEnd([this] { ... })`.
    Sound &onEnd(std::function<void()> code);
    Sound &onEnd(std::function<void(SoundEnd why)> code);

  private:
    friend class Game;
    Sound(std::weak_ptr<detail::SoundState> state, std::uint64_t id) : state_(std::move(state)), id_(id) {}
    std::shared_ptr<detail::SoundState> use(const char *call) const; // null when there is nothing to do

    std::weak_ptr<detail::SoundState> state_;
    std::uint64_t id_ = 0;
};

} // namespace oro
