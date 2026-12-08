// The scenes of the game. In the debug build (`make`, `make run`) this file goes into the game library (bin/debug/game.so,
// .dll, .dylib) : change a scene, press F5 in the game (or start it with `--reload auto` : each save) and it is rebuilt and
// reloaded without closing the window ; the scene goes on with the values it names (OROSMO_KEEP). `make release` links it in
// the program, as any other file.
#include "scenes/level.hpp"

OROSMO_SCENES(scenes)
{
    scenes.addScene<Level>("level");
}
