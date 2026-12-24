#include <tint/tint.hpp>

extern "C" int tintValue(void); // value.c

int tint::fromProgram()
{
    int unused; // a warning: must not stop the build of a game that uses this addon
    return 40 + tintValue();
}
