// REN-05 : tampon des lumières (groupe 0, binding 1, std430), même disposition que `GpuLightHeader` + `GpuLight`
// (include/orosmo/renderer/light.hpp, vérifiée par static_assert et par tests/renderer/forward_plus_tests.cpp).
// Types : 0 aucune, 1 ambiante, 2 directionnelle (direction VERS la lumière), 3 ponctuelle, 4 projecteur (direction = faisceau),
// 5 rectangle, 6 disque (REN-42, area_lights.glsl : direction = normale de la face qui éclaire, axis = sens de la largeur).
#ifndef OROSMO_LIGHT_BLOCK_GLSL
#define OROSMO_LIGHT_BLOCK_GLSL

struct LightStruct
{
    int type;

    vec3 position;
    vec3 direction;
    vec3 color;

    float strength;

    float outerCone;
    float innerCone;
    float a;
    float b;

    vec3 axis; // REN-42 : lumières de surface (area_light.hpp)
    float halfWidth;
    float halfHeight;
    float twoSided;
    float _pad[2];
};

// REN-42 : table LTC (kLtcTable, area_light.hpp), OROSMO_LTC_TABLE_SIZE² cases de deux vec4.
#define OROSMO_LTC_TABLE_SIZE 32

// readonly (M10 bis L15) : aucun shader ne l'écrit ; le backend OpenGL n'ajoute alors pas de barrière entre des dessins qui le lisent.
layout(set = 0, binding = 1, std430) readonly buffer LightBlock
{
    int size;

    vec4 AmbientLightColor;
    float AmbientLightStrength;

    vec4 ltcTable[OROSMO_LTC_TABLE_SIZE * OROSMO_LTC_TABLE_SIZE * 2]; // offset 48 (kLightTableOffset)
    LightStruct lights[];                                               // kLightArrayOffset
} lights;

#endif
