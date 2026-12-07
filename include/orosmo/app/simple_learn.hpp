// The preload learned by playing (API-33, one file per scene since API-36) : its merge, the old file and the project setting,
// without the GPU (src/app/simple_learn.cpp). The file itself : orosmo/assets/preload_asset.hpp.
//
// While a debug or dev build plays, the engine notes what each scene loads in `start` (and `loading` of a scene started anyway)
// and in `desyncStart`, in the order of first use ; nothing of `update`, `fixedUpdate` or the callbacks. At the end of the scene
// the pass is merged into `assets/preload/<scene>.preload.json` (the project's assets folder, versioned with it ; compiled into
// `<scene>.preload.asset` beside the final program by `orosmo-assets`). The game then waits for the `start` part only when it
// prepares the scene (`prepareScene`, the transitions of `changeScene`) ; the `desyncStart` part is read in the background.
//
// Deterministic : items in their order of first use, nothing from a clock ; written only when it changes.
#pragma once

#include <orosmo/app/simple.hpp>
#include <orosmo/assets/preload_asset.hpp>
#include <orosmo/core/error.hpp>

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace oro::detail
{

inline constexpr int kDefaultTestPictures = 120;

using LearnedItem = orosmo::assets::PreloadEntry;
using LearnedScene = orosmo::assets::ScenePreload;
// By scene name.
using LearnedScenes = std::map<std::string, LearnedScene, std::less<>>;

Preload::Kind toPreloadKind(orosmo::assets::PreloadKind kind) noexcept;
orosmo::assets::PreloadKind toAssetKind(Preload::Kind kind) noexcept;

// What a merge did.
struct LearnedMerge
{
    bool reset = false;       // too much changed (or `relearn`) : the pass replaced what was learned, copies too
    std::size_t differ = 0;   // items in one of the two only
    std::size_t compared = 0; // items in either
    std::size_t added = 0;    // items new to the scene
    std::size_t dropped = 0;  // items of the file this pass did not use
};

// Refines `into` (what the file says about a scene) with `pass` (one run of it, in the order of first use). Every pass plays
// `start` and `desyncStart` in full : the items of both parts are those of the pass, in its order (what it did not use is
// dropped, even if it may come back : a game that loads one car of many keeps only the last one). Then :
//   - more than a third of the items differing between the file and the pass (`differ * 3 > compared`, the file knowing some),
//     or `relearn` : the scene changed : `into` becomes the pass, copies too (`reset`) ;
//   - otherwise the copies of an item are the larger of the file and the pass (a start that makes 3 or 4 of a thing : 4 ready).
LearnedMerge mergeLearned(LearnedScene &into, const LearnedScene &pass, bool relearn = false);

// API-33 : the old file, one for all scenes (`assets/preload.learned.json`, items with `when` : start, desync, update). Read to
// be converted once into files per scene : what was used in `update` is dropped. Not JSON, another version : an error.
orosmo::core::Result<LearnedScenes> parseLegacyLearned(std::string_view text);

// `OROSMO_PRELOAD` of the project (config.mk) : words `learn` (debug builds learn and refine), `test` (`make release` first plays
// the scenes never analysed), `off` (neither). Unknown words are kept to be reported.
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
