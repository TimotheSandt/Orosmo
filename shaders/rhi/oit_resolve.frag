#version 450
// REN-40 (M10 bis L5) : composition de l'OIT pondéré sur la couleur opaque de la scène (avec blit.vert). Moyenne pondérée des
// couches (accumulation.rgb / accumulation.a), posée avec l'opacité 1 − révélation par le mélange du pipeline
// (SRC_ALPHA, ONE_MINUS_SRC_ALPHA). Un pixel sans transparent (révélation 1) est rejeté : la scène n'y change pas.
layout(set = 0, binding = 0) uniform sampler2D accumulationTexture;
layout(set = 0, binding = 1) uniform sampler2D revealageTexture;

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 FragColor;

void main()
{
    ivec2 texel = ivec2(gl_FragCoord.xy);
    float revealage = texelFetch(revealageTexture, texel, 0).r;
    if (revealage >= 1.0f)
    {
        discard;
    }
    vec4 accumulation = texelFetch(accumulationTexture, texel, 0);
    // Débordement du demi-flottant (beaucoup de couches proches) : la moyenne reste bornée.
    if (isinf(max(max(abs(accumulation.r), abs(accumulation.g)), abs(accumulation.b))))
    {
        accumulation.rgb = vec3(accumulation.a);
    }
    vec3 average = accumulation.rgb / max(accumulation.a, 1e-5f);
    FragColor = vec4(average, 1.0f - revealage);
}
