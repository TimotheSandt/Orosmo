// What HudView.cui shows : the scene writes these fields, the screen follows.
#pragma once

#include <string>

struct HudState
{
    std::string title = "{{PROJECT_NAME}}";
    std::string line;
};
