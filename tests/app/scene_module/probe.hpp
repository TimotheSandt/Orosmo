// API-29 : ce que les scènes de la bibliothèque de test (scenes.cpp) écrivent pour le test (`data<ReloadProbe29>()`, partagé par
// le nom du type entre l'exécutable des tests et chaque version de la bibliothèque).
#pragma once

#include <orosmo/app/simple.hpp>

#include <cstddef>
#include <cstdint>
#include <string>

struct ReloadProbe29
{
    int version = 0; // de la bibliothèque qui a fait la dernière mise à jour
    int starts = 0;
    int stops = 0;
    int reloaded = 0;
    int counter = 0;
    double speed = 0.0;
    int extra = 0;
    int hits = 0;
    int inner = 0;
    int beats = 0; // un std::atomic gardé
    std::string name;
    std::uint32_t ball = 0; // index de l'objet
    bool ballExists = false;
    bool sawReloadKey = false; // la touche de rechargement vue par le jeu (jamais)
    int threadTicks = 0;       // `every` + `onMainThread`
    int monitorStarts = 0;
    int monitorTicks = 0;
    int monitorVersion = 0;
    // API-31 : `after` and `Sound::onEnd` set by the scene, dropped by a reload ; `reloaded()` sets a wait again.
    std::string tone; // a short sound, given by the test (empty : none played)
    int waits = 0;
    int soundEnds = 0;
    int rearmed = 0;
    int repeats = 0; // API-35 : `repeat` set by `start`, dropped by a reload too
    // API-37 : a work of `background` asked by `start` (cancelled by a reload) and by `reloaded()` : the version of its `then`.
    int backgroundThens = 0;
    int backgroundVersion = 0;
    int backgroundRearmed = 0;
    int backgroundWorkMs = 300; // how long the work of `start` lasts unless cancelled (read on the main thread, at `start`)
    // API-39 : a model played once with `Animation::onEnd` by `start` (a glTF file given by the test ; empty : none).
    std::string arm;
    int animationEnds = 0;
    // API-38 : the `Timer`s of `start` (`after`, `repeat`, `every`), kept here, outside the library : a reload drops their timers.
    oro::Timer afterTimer;
    oro::Timer repeatTimer;
    oro::Timer everyTimer;
    // API-42 : a `GpuBuffer` of the scene (8 floats, 2.5), kept by a reload that keeps the values ; its reads (`cellReads`).
    bool cellsAlive = false;
    std::size_t cellCount = 0;
    int cellReads = 0;
    float cellValue = 0.0f;
};
