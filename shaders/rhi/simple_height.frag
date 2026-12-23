#version 450
// API-42 : éclairage du plan de hauteurs (simple_height.vert) : ambiante, directionnelles (diffuse), ponctuelles et projecteurs
// (lights.glsl), lumières de surface en diffus seul (REN-42, area_lights.glsl). Pas d'ombres (GAPS).
#include "../include/orosmo/math.glsl"
#include "../include/orosmo/lights.glsl"
#include "frame_data.glsl"
#include "light_block.glsl"
#ifndef OROSMO_NO_AREA_LIGHTS // aucune lampe de surface dans la scène : son calcul alourdit tout le programme, même jamais atteint
#include "area_lights.glsl"
#endif

layout(location = 0) in vec3 normal;
layout(location = 1) in vec3 crntPos;
layout(location = 2) in vec3 color;

layout(location = 0) out vec4 FragColor;

layout(set = 0, binding = 0, std140) uniform CamBlock
{
    vec3 position;
    mat4 matrix;
} camera;

layout(push_constant) uniform Push
{
    mat4 model;
    vec4 size;
    vec4 color;
    ivec4 flags;
} pc;

void main()
{
    vec3 n = normalize(normal);
    if (!gl_FrontFacing)
    {
        n = -n; // vu par en dessous
    }
    vec3 l = lights.AmbientLightColor.rgb * lights.AmbientLightStrength;
    const vec3 offset = (frame.cameraWorldHigh.xyz + frame.cameraWorldLow.xyz) - frame.cameraRelativeOrigin.xyz;
    for (int i = lights.first; i < lights.size; i = lights.lights[i].next)
    {
        const LightStruct light = lights.lights[i];
        if (light.type == 1)
        {
            l += light.color * light.strength;
        }
        else if (light.type == 2)
        {
            l += light.color * light.strength * saturate(dot(n, normalize(light.direction)));
        }
        else if (light.type == 3 || light.type == 4)
        {
            const bool spot = light.type == 4;
            l += localLightRadianceInRange(light.position - offset, light.color, light.strength, light.a, light.b, light.range, crntPos, n,
                                           camera.position, spot ? 64.0 : 16.0, light.direction, light.outerCone, light.innerCone, spot);
        }
#ifndef OROSMO_NO_AREA_LIGHTS
        else if (isAreaLight(light.type))
        {
            const vec3 center = light.position - offset;
            l += light.color * light.strength * areaLightWindow(light, center, crntPos) * areaLightFormFactor(light, center, crntPos, n);
        }
#endif
    }
    FragColor = vec4(color * l, pc.color.a);
}
