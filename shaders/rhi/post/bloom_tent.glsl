// REN-18 : filtre tente 3×3 (poids 1 2 1) des agrandissements du bloom, partagé par bloom_up.frag et tonemap.frag (G1343).
#ifndef OROSMO_BLOOM_TENT_GLSL
#define OROSMO_BLOOM_TENT_GLSL

// Neuf lectures bilinéaires écartées de `radius` texels. À un texel d'écart (rayon par défaut), ce sont dans chaque direction quatre
// texels voisins aux poids (1 - f, 2 - f, 1 + f, f) / 4, f étant la partie fractionnaire : deux lectures bilinéaires par direction les
// donnent exactement, soit quatre au lieu de neuf.
vec3 bloomTent(sampler2D source, vec2 uv, vec2 texel, float radius)
{
    if (radius == 1.0)
    {
        vec2 p = uv / texel - 0.5;
        vec2 f = fract(p);
        vec2 first = p - f; // texel à gauche (au-dessus) du point
        vec2 weightLow = 0.75 - 0.5 * f;
        vec2 weightHigh = 0.25 + 0.5 * f;
        vec2 low = (first - 0.5 + (0.5 - 0.25 * f) / weightLow) * texel;
        vec2 high = (first + 1.5 + 0.25 * f / weightHigh) * texel;
        return (texture(source, low).rgb * weightLow.x + texture(source, vec2(high.x, low.y)).rgb * weightHigh.x) * weightLow.y +
               (texture(source, vec2(low.x, high.y)).rgb * weightLow.x + texture(source, high).rgb * weightHigh.x) * weightHigh.y;
    }
    vec2 d = texel * radius;
    vec3 sum = texture(source, uv).rgb * 4.0;
    sum += (texture(source, uv + vec2(-d.x, 0.0)).rgb + texture(source, uv + vec2(d.x, 0.0)).rgb + texture(source, uv + vec2(0.0, -d.y)).rgb +
            texture(source, uv + vec2(0.0, d.y)).rgb) * 2.0;
    sum += texture(source, uv + vec2(-d.x, -d.y)).rgb + texture(source, uv + vec2(d.x, -d.y)).rgb + texture(source, uv + vec2(-d.x, d.y)).rgb +
           texture(source, uv + vec2(d.x, d.y)).rgb;
    return sum / 16.0;
}

#endif
