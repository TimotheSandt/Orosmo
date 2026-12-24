#pragma once

#include <closed/closed.hpp>
#include <orosmo/orosmo.hpp>
#include <tint/tint.hpp>

#include <cstdio>

struct Level : oro::Scene
{
    void start() override
    {
        std::printf("game: tint %d, closed %d\n", tint::fromGame(), closed::value());
        std::fflush(stdout);
        placeCamera({0.0f, 1.0f, 4.0f}, {0.0f, 0.0f, 0.0f});
    }
};
