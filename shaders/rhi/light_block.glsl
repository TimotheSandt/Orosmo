// REN-05 : tampon des lumières (groupe 0, binding 1, std430), même disposition que `GpuLightHeader` + `GpuLight`
// (include/orosmo/renderer/light.hpp, vérifiée par static_assert et par tests/renderer/forward_plus_tests.cpp).
// Types : 0 aucune, 1 ambiante, 2 directionnelle (direction VERS la lumière), 3 ponctuelle, 4 projecteur (direction = faisceau),
// 5 rectangle, 6 disque (REN-42, area_lights.glsl : direction = normale de la face qui éclaire, axis = sens de la largeur), 7 pavé :
// les six rectangles d'un objet lumineux réunis à l'envoi (G1361, LightManager::upload ; direction, axis : deux de ses axes).
#ifndef OROSMO_LIGHT_BLOCK_GLSL
#define OROSMO_LIGHT_BLOCK_GLSL

struct LightStruct
{
    int type;
    int next;        // G1361 : rang de la prochaine lumière qui éclaire (lights.size : aucune)
    float range;     // G1361 : portée (lightRange), calculée une fois à l'envoi
    float halfDepth; // G1361 : pavé, demi-taille le long de `direction` (0 : lumière plate)

    vec3 position;
    float reach; // G1421 : au-delà de cette distance de `position`, elle n'éclaire pas (portée + demi-diagonale ; ambiante, directionnelle : infinie)
    vec3 direction;
    float pad2;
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
    float parts; // G1363 : rectangle, morceaux le long de `axis` (sa largeur, le plus grand côté) pour le calcul de loin
    float boundingRadius; // G1361 : lumière de surface, demi-diagonale
};

// REN-42 : table LTC (kLtcTable, area_light.hpp), OROSMO_LTC_TABLE_SIZE² cases de deux vec4.
#define OROSMO_LTC_TABLE_SIZE 32

// readonly (M10 bis L15) : aucun shader ne l'écrit ; le backend OpenGL n'ajoute alors pas de barrière entre des dessins qui le lisent.
layout(set = 0, binding = 1, std430) readonly buffer LightBlock
{
    int size;
    // G1361 : parcours des lumières qui éclairent, chaînées par `next` : for (int i = lights.first; i < lights.size; i = lights.lights[i].next).
    // Les lumières de surface sont à la fin de la chaîne, à partir de `firstArea` (lights.size : aucune) ; celles qui n'ont pas d'ombre la
    // ferment, à partir de `firstUnshadowedArea` (G1400).
    int first;
    int firstArea;
    int firstUnshadowedArea;

    vec4 AmbientLightColor;
    float AmbientLightStrength;
    int firstLocal; // G1470 : ponctuelles et projecteurs sans ombre : de `firstLocal` à `firstArea` exclu (égaux : aucun)
    // G1473 : les mêmes, quatre par quatre (appendLightGroups) : cases `size` à `size + localGroups` exclu de `lights` (GpuLightGroup, light.hpp) : position et
    // carré de `reach` de chacune dans (position, reach), (direction, pad2), (color, strength) et (axis, halfWidth) ; rangs dans outerCone,
    // innerCone, a et b ; carré nul : place vide.
    int localGroups;

    vec4 ltcTable[OROSMO_LTC_TABLE_SIZE * OROSMO_LTC_TABLE_SIZE * 2]; // offset 48 (kLightTableOffset)
    LightStruct lights[];                                               // kLightArrayOffset
} lights;

#endif
