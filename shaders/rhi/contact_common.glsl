// G1450 : ombres de contact calculées avant la scène (ShadowFeature, passes « shadow.contact.tiles » et « shadow.contact »). Un carré
// (tile) couvre 16 × 16 pixels de la pré-passe ; il garde un plan de profondeur qui majore tous ses pixels. La profondeur (reverse-Z) est
// affine à l'écran sur un plan : deux carrés de la même surface plane ont le même plan, à l'arrondi près.
#ifndef OROSMO_CONTACT_COMMON_GLSL
#define OROSMO_CONTACT_COMMON_GLSL

#define OROSMO_CONTACT_TILE 16 // côté d'un carré (pixels) : kContactTile (shadow_feature.hpp)
#define OROSMO_CONTACT_GROUP (OROSMO_CONTACT_TILE / 2) // côté du groupe qui le traite, un élément pour 2 × 2 pixels

// Texel d'un carré : x : profondeur du plan majorant au centre du carré, y, z : sa pente (par pixel), w : épaisseur de ce que le carré
// contient sous ce plan (profondeur ; 0 : plan parfait), négatif : rien (ciel).
// Passe suivante (« shadow.contact.reach »), un entier par carré : pas à faire, [bits 0 à 7, bits 8 à 15) ; 0 : aucun.
vec2 orosmoContactTileCenter(ivec2 tile) { return (vec2(tile) + 0.5) * float(OROSMO_CONTACT_TILE); }

// Coordonnées de clip du point vu au pixel `pixel` (centre) à la profondeur `depth`. À inclure après frame_data.glsl.
#ifdef OROSMO_FRAME_DATA_GLSL
vec4 orosmoContactClip(vec2 pixel, float depth, vec2 size)
{
    const vec4 ndc = vec4(2.0 * pixel.x / size.x - 1.0, 1.0 - 2.0 * pixel.y / size.y, depth, 1.0);
    const mat4 m = frame.invViewProj;
    return ndc / dot(vec4(m[0][3], m[1][3], m[2][3], m[3][3]), ndc);
}
#endif

#endif
