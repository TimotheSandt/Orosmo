// REN-40 (M10 bis L5) : poids de l'OIT pondéré (McGuire et Bavoil 2013, équation 7). Même formule que `oitWeight`
// (src/renderer/oit.cpp) : toute modification se reporte dans les deux (tests/renderer/oit_tests.cpp les compare).
#ifndef OROSMO_OIT_GLSL
#define OROSMO_OIT_GLSL

// `viewDepth` : |z| en espace vue (mètres) ; `alpha` : opacité du fragment.
float oitWeight(float viewDepth, float alpha)
{
    float z = abs(viewDepth);
    float a = z / 5.0f;
    float b = z / 200.0f;
    float b3 = b * b * b;
    return alpha * clamp(10.0f / (1e-5f + a * a + b3 * b3), 1e-2f, 3e3f);
}

#endif
