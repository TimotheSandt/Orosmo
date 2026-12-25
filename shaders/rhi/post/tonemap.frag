#version 450
// REN-17 : exposition (manuelle × automatique), tonemapping, puis encodage sRGB de sortie.
// Variantes, au lieu d'une passe de plus sur l'image par effet voisin :
//   OROSMO_TONEMAP_BLOOM (G1343) : ajoute d'abord à la scène le bloom de l'effet juste avant ;
//   OROSMO_TONEMAP_LUT, OROSMO_TONEMAP_VIGNETTE (G1442) : applique l'étalonnage puis le vignettage des effets juste après (mêmes
//   formules que color_grading.frag et vignette.frag).
#include "post_common.glsl"
#ifdef OROSMO_TONEMAP_BLOOM
#include "bloom_tent.glsl"

layout(set = 1, binding = 2) uniform sampler2D bloom;
#endif
#ifdef OROSMO_TONEMAP_LUT
layout(set = 1, binding = 3) uniform sampler3D lut;
#endif

layout(set = 1, binding = 0) uniform sampler2D scene;
layout(set = 1, binding = 1, std140) uniform ExposureBlock
{
    vec4 state; // x : exposition automatique (1 sans exposition automatique), y : luminance moyenne, z : exposition visée
} autoExposure;

layout(push_constant) uniform Push
{
    vec4 params; // x : exposition manuelle (linéaire), y : point blanc, z : opérateur, w : 1 = encoder en sRGB
    vec4 bloomParams; // xy : taille d'un texel du bloom, z : rayon du filtre (texels), w : intensité
    vec4 lutParams;   // x : (taille - 1) / taille, y : 0,5 / taille, z : force, w : largeur / hauteur de l'image
    vec4 vignette;    // intensité, rayon, douceur, rondeur
} pc;

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 FragColor;

void main()
{
    vec4 source = texture(scene, uv);
#ifdef OROSMO_TONEMAP_BLOOM
    source.rgb += bloomTent(bloom, uv, pc.bloomParams.xy, pc.bloomParams.z) * pc.bloomParams.w;
#endif
    vec3 c = source.rgb * (pc.params.x * autoExposure.state.x);
    c = tonemap(int(pc.params.z + 0.5), c, pc.params.y);
    if (pc.params.w > 0.5)
    {
        c = linearToSrgb(saturate(c));
    }
#ifdef OROSMO_TONEMAP_LUT
    c = mix(c, texture(lut, saturate(c) * pc.lutParams.x + pc.lutParams.y).rgb, pc.lutParams.z);
#endif
#ifdef OROSMO_TONEMAP_VIGNETTE
    c *= vignetteFactor(uv, pc.lutParams.w, pc.vignette);
#endif
    FragColor = vec4(c, source.a);
}
