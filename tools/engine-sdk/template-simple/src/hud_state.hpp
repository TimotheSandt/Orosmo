// What HudView.cui shows : the scene writes these fields, the screen follows.
#pragma once

#include <orosmo/orosmo.hpp>

#include <string>

struct HudState
{
    std::string title = "{{PROJECT_NAME}}";
    std::string line;
    OROSMO_KEEP(title, line) // kept with the scene when its code is reloaded
};
