// G1312, G1380, G1471 : ce que l'agrandissement d'une tuile accepte. Partagé par le matériau (half_lighting.glsl, area_upsample.glsl) et par
// la passe qui calcule les bords d'avance (area_edges.comp) : mêmes seuils, donc mêmes bords.
#ifndef OROSMO_HALF_MATCH_GLSL
#define OROSMO_HALF_MATCH_GLSL

const float kHalfPlaneTolerance = 0.005; // écart de profondeur accepté, en part de la distance
// Écart accepté entre les normales encodées (carré octaédrique [0, 1]²) : 0,1, soit 10 à 25 degrés selon la direction. Comparées
// encodées : pas de décodage par voisin ; sur la couture du carré, deux normales proches paraissent loin (calcul entier).
const float kHalfNormalDistance2 = 0.01;
// Part du filtre à garder au moins. Le long d'un angle entre deux surfaces, il ne reste que les voisins du côté opposé à l'angle : leur
// valeur, prise plus loin, serait décalée (l'angle paraîtrait trop clair). Sous trois quarts, calcul entier.
const float kHalfMinWeight = 0.75;
// Lumières locales : écart entre voisins, en part de la plus grande valeur, au-delà duquel l'agrandir l'étalerait (pied d'une lampe posée
// sur une surface). À 0,25 : même temps, 59 pixels à plus de 1/255 au lieu de 10 dans la scène `lighting`, 9/255 au plus au lieu de 2.
const float kHalfAreaEdge = 0.06;

// `guide` : texel du repère (normale encodée, profondeur linéaire) ; `expected` : profondeur qu'y aurait le plan de la surface ;
// `encoded` : sa normale. guide.z vaut 0 sans surface : l'écart n'est alors jamais sous la tolérance.
bool halfSameSurface(vec4 guide, float expected, vec2 encoded)
{
    const vec2 turned = guide.xy - encoded;
    return abs(guide.z - expected) < kHalfPlaneTolerance * guide.z && dot(turned, turned) < kHalfNormalDistance2;
}

bool halfLightEdge(vec3 lowest, vec3 highest) { return any(greaterThan(highest - lowest, kHalfAreaEdge * highest + vec3(0.01))); }

// Lumières locales : `error`, écart estimé entre leur somme `light` et une ligne droite entre deux texels (localSharpness).
bool halfTooSharp(vec3 light, float error) { return error > 0.01 * max(light.r, max(light.g, light.b)) + 0.001; }

// Alpha de la première tuile des bords (G1471) : profondeur linéaire du pixel (2x + 1, 2y), dont les trois derniers bits du flottant de 16 bits
// disent quels pixels du bloc ont été calculés (bit 0 : (1, 0), 1 : (0, 1), 2 : (1, 1)). Précision restante : 0,8 %.
float halfEdgeCode(float depth, uint pixels) { return unpackHalf2x16((packHalf2x16(vec2(clamp(depth, 1.0e-3, 6.0e4), 0.0)) & 0xfff8u) | pixels).x; }
uint halfEdgePixels(float code) { return packHalf2x16(vec2(code, 0.0)) & 7u; }
const float kHalfEdgeDepthTolerance = 0.02; // le pixel est celui de la pré-passe, pas un dessin posé devant (en part de la distance)

#endif
