// The preload learned by playing (API-33) : the file, its merge and the project setting, without the GPU (src/app/simple_learn.cpp).
//
// While a debug or dev build plays, the engine notes what each scene loads (models, objects, groups, textures, sounds), in the
// order of first use, also during `update`. At the end of each scene the pass is merged into `assets/preload.learned.json` (the
// project's assets folder, versioned with it ; copied beside the final program by `make release`). The game then prepares a scene
// from that file (`prepareScene`, the transitions of `changeScene`), as if its `static void preload` listed it, in that order.
//
//     {
//       "version": 1,
//       "about": "...",
//       "scenes": {
//         "level": [
//           {"kind": "model", "name": "models/player.glb", "copies": 1, "when": "start"},
//           {"kind": "group", "name": "rocks", "copies": 1, "when": "desync"},
//           {"kind": "sound", "name": "sounds/wind.ogg", "copies": 1, "when": "update"}
//         ],
//         "menu": []
//       }
//     }
//
// Deterministic : scenes by name, items in their order of priority, nothing from a clock ; written only when it changes.
#pragma once

#include <orosmo/app/simple.hpp>
#include <orosmo/core/error.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace oro::detail
{

inline constexpr std::string_view kLearnedFileName = "preload.learned.json";
inline constexpr int kLearnedVersion = 1;
inline constexpr int kDefaultTestPictures = 120;

// When a scene first used an item : in `start` (or `loading`, before it), in `desyncStart`, or later (`update`...).
enum class LearnedWhen : std::uint8_t
{
    Start,
    Desync,
    Update,
};

struct LearnedItem
{
    Preload::Kind kind = Preload::Kind::Model;
    std::string name;       // as the scene gave it (`model("models/tree.glb")`, `object("props/rock")`)
    int copies = 1;         // calls before its first `update` (each `model` / `object` makes its own) ; at least 1
    LearnedWhen when = LearnedWhen::Start;
    bool operator==(const LearnedItem &) const = default;
};

// By scene name ; the items of a scene in their order of priority.
using LearnedScenes = std::map<std::string, std::vector<LearnedItem>, std::less<>>;

const char *learnedKindName(Preload::Kind kind) noexcept;
const char *learnedWhenName(LearnedWhen when) noexcept;

// The file as written ; parsed back : the same scenes and items. An unknown kind or `when`, a wrong version or a file that is
// not JSON : an error (the game warns and starts again from nothing).
std::string writeLearned(const LearnedScenes &scenes);
orosmo::core::Result<LearnedScenes> parseLearned(std::string_view text);

// What a merge did.
struct LearnedMerge
{
    bool reset = false;      // too much changed : the pass replaced what was learned
    std::size_t differ = 0;  // items of `start` / `desyncStart` in one of the two only
    std::size_t compared = 0; // items of `start` / `desyncStart` in either
    std::size_t added = 0;    // items new to the scene
    std::size_t pruned = 0;   // items whose file is gone, not seen in this pass
};

// Refines `into` (what the file says about a scene) with `pass` (one run of it, in the order of first use) :
//   - what `start` and `desyncStart` load is played in full by every pass : more than half of those items differing from the file
//     (`differ * 2 > compared`, the file knowing some) means the scene changed : `into` becomes the pass (`reset`) ;
//   - otherwise the items of `start`, then of `desyncStart`, are those of the pass, in its order (copies too) ; the others (used
//     later, or no longer at the start) are kept, in their order, and what the pass used later for the first time comes in right
//     after what it used just before ;
//   - an item not seen in this pass whose file is gone (`exists` false) is dropped.
LearnedMerge mergeLearned(std::vector<LearnedItem> &into, const std::vector<LearnedItem> &pass,
                          const std::function<bool(const LearnedItem &)> &exists);

// `OROSMO_PRELOAD` of the project (config.mk) : words `learn` (debug builds learn and refine), `test` (`make release` first plays
// every scene), `off` (neither). Unknown words are kept to be reported.
struct PreloadSetting
{
    bool learn = true;
    bool test = true;
    std::vector<std::string> unknown;
};
PreloadSetting parsePreloadSetting(std::string_view value);

// The value of a variable of make files read in order (config.mk, then config.local.mk), as make gives it to its recipes :
// `=`, `:=`, `::=` set it, `?=` only when unset, `+=` adds a word ; `initial` : from the environment. Comments (#) are cut, a
// value with `$` is not expanded (taken as written). Empty optional : never set.
std::optional<std::string> makeVariable(const std::vector<std::string> &files, std::string_view name, std::optional<std::string> initial);

} // namespace oro::detail
