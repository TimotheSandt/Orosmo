#version 450
// Grain : la texture est répétée sur l'image et décalée à chaque image. Mélangé par 2 × source × destination : 0,5 ne change rien.
layout(set = 1, binding = 0) uniform sampler2D grain;

layout(push_constant) uniform Push
{
    vec4 params; // xy : décalage de l'image en cours (texels), z : intensité, w : taille d'un grain (pixels)
} pc;

layout(location = 0) out vec4 FragColor;

void main()
{
    vec2 texel = floor(gl_FragCoord.xy / pc.params.w) + pc.params.xy;
    float value = texelFetch(grain, ivec2(texel) % textureSize(grain, 0), 0).r;
    FragColor = vec4(vec3(0.5 + (value - 0.5) * 0.5 * pc.params.z), 1.0);
}
