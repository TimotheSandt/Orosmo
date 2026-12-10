#version 450
// M10 L6 (REN-15) : ciel d'une face de capture (GiFeature), dessiné avant la géométrie : ce que la sonde voit quand rien n'est
// touché. Radiance = ambiante de la scène, plus l'environnement de l'IBL (niveau 0 du cube × intensité diffuse) avec OROSMO_IBL :
// une sonde à l'air libre retrouve l'éclairage ambiant d'avant. a = 0 (rien touché).

#include "../include/orosmo/math.glsl"
#include "light_block.glsl"
#ifdef OROSMO_IBL
#include "../include/orosmo/pbr.glsl"
#include "frame_data.glsl"
#include "ibl.glsl"
#endif
#include "gi_common.glsl"

layout(location = 0) in vec2 ndc;
layout(location = 0) out vec4 captured;

// Même bloc que gi_capture.vert/frag (une seule mise à jour par face, gardée d'un pipeline à l'autre) : probe.w = face (0 à 5).
layout(push_constant) uniform Push
{
    mat4 viewProj;
    vec4 probe;
} pc;

void main()
{
    int f = int(pc.probe.w);
    vec3 forward = giFaceForward(f);
    vec3 up = giFaceUp(f);
    vec3 d = normalize(forward + cross(forward, up) * ndc.x + up * ndc.y); // NDC y = +1 en haut (A26), comme giCaptureDirection
    vec3 sky = lights.AmbientLightColor.rgb * lights.AmbientLightStrength;
#ifdef OROSMO_IBL
    sky += textureLod(iblEnvironment, d, 0.0).rgb * ibl.params.x;
#endif
    captured = vec4(sky, 0.0);
}
