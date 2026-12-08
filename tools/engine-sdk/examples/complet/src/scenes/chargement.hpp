// L'écran de chargement : une scène ordinaire, montrée par le moteur quand on change vers une scène qui n'est pas encore
// prête (`game.setLoadingScene("chargement")` dans main.cpp). Elle ne décide rien : elle lit où en est la scène attendue,
// et le moteur passe à celle-ci dès qu'elle est prête.
#pragma once

#include <orosmo/orosmo.hpp>

#include "ChargementView.gen.h"
#include "chargement_state.hpp"

#include <string>

struct Chargement : oro::Scene
{
    ChargementState etat;
    oro::Entity signe{}; // un cube qui tourne pendant l'attente
    float angle = 0.0f;
    OROSMO_KEEP(etat, signe, angle) // gardés quand le code est rechargé

    void start() override
    {
        using namespace oro;
        signe = cube({.color = Color::orange});
        sunLight({-0.6f, -0.8f, -0.5f});
        ambientLight(0.35f);
        placeCamera({0.0f, 1.0f, 4.0f}, {0.0f, 0.0f, 0.0f});
        showView(cui::ChargementView{.state = &etat});
    }

    void update(float dt) override
    {
        using namespace oro;
        angle += 90.0f * dt;
        setRotation(signe, {angle * 0.5f, angle, 0.0f});
        // `loadingTarget()` : la scène attendue ; `sceneProgress` : où en est sa préparation.
        const SceneProgress attendue = sceneProgress(loadingTarget());
        etat.titre = "Chargement : " + loadingTarget();
        etat.avancement = attendue.fraction;
        etat.detail = std::to_string(static_cast<int>(attendue.fraction * 100.0f)) + " %" +
                      (attendue.current.empty() ? std::string() : "  (" + attendue.current + ")");
    }
};
