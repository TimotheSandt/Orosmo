#version 450
// REN-15 : report des réflexions écran dans la scène (SsrFeature, passe « post.ssr.composite »). `reflections` porte la scène avec son
// reflet là où ssr.frag en a trouvé un (alpha 1), rien ailleurs (alpha 0) : les autres pixels de la scène ne sont ni lus ni écrits.
// L'alpha de la scène est gardé (masque d'écriture RGB du pipeline).
layout(set = 1, binding = 0) uniform sampler2D reflections;

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;

void main()
{
    vec4 color = textureLod(reflections, uv, 0.0); // échantillonneur au plus proche, même taille que la scène
    if (color.a == 0.0)
    {
        discard;
    }
    outColor = color;
}
