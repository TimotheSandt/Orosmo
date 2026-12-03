// A scene : `start` once, `fixedUpdate` at the physics rate, `update` at each picture.
#pragma once

#include <orosmo/orosmo.hpp>

#include "HudView.gen.h" // generated from HudView.cui
#include "hud_state.hpp"

#include <string>

struct Level : oro::Scene
{
    HudState hud; // first : the view points to it (new fields go below)
    oro::Entity ball{};
    float speedY = 0.0f;
    int bounces = 0;
    // What goes on when the code is reloaded (F5) ; the rest starts again from its value above.
    OROSMO_KEEP(hud, ball, speedY, bounces)

    static void actions(oro::Actions &a) { a.add("jump", {oro::Key::Space, oro::Pad::A}); }

    void start() override
    {
        using namespace oro;
        ball = sphere({.position = {0.0f, 4.0f, 0.0f}, .color = Color::orange});
        plane({.size = {12.0f, 1.0f, 12.0f}, .color = Color::green});
        cube({.position = {-2.5f, 0.5f, -1.0f}, .color = Color::blue});
        sunLight({-0.5f, -0.8f, -0.4f});
        ambientLight(0.3f);
        placeCamera({0.0f, 3.5f, 9.0f}, {0.0f, 1.5f, 0.0f});
        showView(cui::HudView{.state = &hud});
    }

    void fixedUpdate(float dt) override // rules and movement : always the same dt
    {
        speedY -= 9.81f * dt;
        position(ball).y += speedY * dt;
        if (position(ball).y < 0.5)
        {
            position(ball).y = 0.5;
            if (speedY < -1.0f)
                ++bounces;
            speedY = -speedY * 0.8f;
        }
    }

    void update(float) override
    {
        if (started("jump"))
            speedY = 6.0f;
        if (started("quit"))
            quit();
        hud.line = "Bounces: " + std::to_string(bounces);
    }
};
