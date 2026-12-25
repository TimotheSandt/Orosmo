#version 450
// REN-19 : SMAA 1x, passe 2/3 : poids de mélange (SMAABlendingWeightCalculationPS de Jimenez et al., variante analytique : aucune
// table AreaTex ni SearchTex embarquée, les aires sont calculées dans le shader par la construction qui produit ces tables).
//
// 1. Diagonales (SMAACalculateDiagWeights, M10 bis L6) : pour un pixel qui a un contour au-dessus, recherche d'une ligne de
//    marches à 45° dans les deux sens (« / » : contours à gauche et au-dessus de chaque pixel ; « \ » : au-dessus et à droite),
//    au plus `params.y` pixels de chaque côté. Une ligne d'au moins 4 pixels donne ses poids (r, g) par l'aire sous la droite de
//    reconstruction (les 16 formes d'extrémités de AreaTex.py, `areadiag` ; aire exacte de la cellule au lieu de son
//    échantillonnage 30 × 30) ; le pixel saute alors le traitement horizontal ET vertical, comme dans la référence.
// 2. Sinon, contours horizontal puis vertical : longueur de la ligne de part et d'autre (texels lus un par un, au plus
//    `params.x`), forme de chaque extrémité (contour croisé du côté du dessus : +1/2, du dessous : -1/2, aucun ou les deux : 0), aire
//    entre le contour et la ligne de reconstruction (hauteur de l'extrémité, 0 au milieu de la ligne : formes L, Z et U).
// 3. Arrondi des coins (SMAADetectHorizontalCornerPattern / Vertical, M10 bis L6) : à l'extrémité la plus proche, si le contour
//    croisé se prolonge (vrai coin d'un objet), le poids est multiplié par `params.z` (SMAA_CORNER_ROUNDING / 100, 0,25 par
//    défaut ; 1 : aucun traitement des coins).
//
// Sortie RGBA8 : r = part du voisin du dessus dans ce pixel, g = part de ce pixel dans le voisin du dessus, b = part du voisin
// de gauche dans ce pixel, a = part de ce pixel dans le voisin de gauche. Repère : y vers le bas (ligne p.y - 1 « dessus »), comme
// le repère de texture de la référence.

layout(set = 1, binding = 0) uniform sampler2D edgesTexture;

layout(push_constant) uniform Push
{
    vec4 params; // x : pas de recherche orthogonale, y : pas de recherche diagonale (0 : pas de diagonales), z : arrondi des coins
    vec4 target; // smaa_tiles.vert
} pc;

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 FragColor;

ivec2 gSize;

vec2 edgesAt(ivec2 p)
{
    if (any(lessThan(p, ivec2(0))) || any(greaterThanEqual(p, gSize)))
    {
        return vec2(0.0);
    }
    return texelFetch(edgesTexture, p, 0).rg;
}
bool leftEdge(ivec2 p) { return edgesAt(p).r > 0.5; }
bool topEdge(ivec2 p) { return edgesAt(p).g > 0.5; }
float leftEdgeF(ivec2 p) { return leftEdge(p) ? 1.0 : 0.0; }
float topEdgeF(ivec2 p) { return topEdge(p) ? 1.0 : 0.0; }

// ── Diagonales ──────────────────────────────────────────────────────────────────────────────────────────────────────────

// Droites de reconstruction des 16 formes (AreaTex.py, `areadiag`) : (p1.x, p1.y, p2.x, p2.y), p2 décalé ensuite de (d, d). Une
// forme à une seule droite la répète dans les deux tables (la moyenne vaut alors cette droite). Source des coordonnées : dépôt
// iryoku/smaa (Jimenez, Echevarria, Masia, Navarro, Gutierrez, 2013, licence de type MIT) ; aucun code n'en est copié.
const vec4 kDiagLineA[16] = vec4[16](vec4(1, 1, 1, 1), vec4(1, 0, 0, 0), vec4(0, 0, 1, 0), vec4(1, 0, 1, 0), vec4(1, 1, 0, 0), vec4(1, 1, 0, 0),
                                     vec4(1, 1, 1, 0), vec4(1, 1, 1, 0), vec4(0, 0, 1, 1), vec4(1, 0, 1, 1), vec4(0, 0, 1, 1), vec4(1, 0, 1, 1),
                                     vec4(1, 1, 1, 1), vec4(1, 1, 1, 1), vec4(1, 1, 1, 1), vec4(1, 1, 1, 1));
const vec4 kDiagLineB[16] = vec4[16](vec4(1, 0, 1, 0), vec4(1, 0, 1, 0), vec4(1, 0, 1, 0), vec4(1, 0, 1, 0), vec4(1, 1, 1, 0), vec4(1, 0, 1, 0),
                                     vec4(1, 1, 1, 0), vec4(1, 0, 1, 0), vec4(1, 0, 1, 1), vec4(1, 0, 1, 1), vec4(1, 0, 1, 0), vec4(1, 0, 1, 0),
                                     vec4(1, 1, 1, 1), vec4(1, 0, 1, 1), vec4(1, 1, 1, 0), vec4(1, 0, 1, 0));

// Aire de la cellule [c, c + 1]² du côté positif de la droite p1 -> p2 (`area1` de AreaTex.py : a (x - xm) + b (y - ym) > 0 avec
// a = p2.y - p1.y, b = p1.x - p2.x), calculée exactement : la cellule coupée par le demi-plan (Sutherland-Hodgman), puis l'aire du
// polygone (au plus 5 sommets).
float cellArea(vec2 p1, vec2 p2, vec2 c)
{
    const vec2 n = vec2(p2.y - p1.y, p1.x - p2.x);
    const vec2 m = 0.5 * (p1 + p2);
    const vec2 corners[4] = vec2[4](c, c + vec2(1.0, 0.0), c + vec2(1.0, 1.0), c + vec2(0.0, 1.0));
    vec2 poly[5];
    int count = 0;
    for (int i = 0; i < 4; ++i)
    {
        const vec2 a = corners[i];
        const vec2 b = corners[(i + 1) % 4];
        const float fa = dot(n, a - m);
        const float fb = dot(n, b - m);
        if (fa > 0.0)
        {
            poly[count++] = a;
        }
        if ((fa > 0.0) != (fb > 0.0))
        {
            poly[count++] = a + (b - a) * (fa / (fa - fb));
        }
    }
    float twice = 0.0;
    for (int i = 0; i < count; ++i)
    {
        const vec2 a = poly[i];
        const vec2 b = poly[(i + 1) % count];
        twice += a.x * b.y - a.y * b.x;
    }
    return 0.5 * abs(twice);
}

// SMAAAreaDiag : `dist` = distances aux deux extrémités, `cc` = contours croisés de chaque côté (2 × horizontal + vertical, 0 à 3),
// rangés comme la table (edgesdiag de AreaTex.py). Moyenne des deux droites possibles de la forme.
vec2 areaDiag(vec2 dist, vec2 cc)
{
    const int cx = int(cc.x + 0.5);
    const int cy = int(cc.y + 0.5);
    const int pattern = (cx & 1) | (((cx >> 1) & 1) << 2) | (((cy >> 1) & 1) << 1) | ((cy & 1) << 3);
    const float d = dist.x + dist.y + 1.0;
    const float left = dist.x;
    vec2 result = vec2(0.0);
    for (int k = 0; k < 2; ++k)
    {
        const vec4 line = k == 0 ? kDiagLineA[pattern] : kDiagLineB[pattern];
        const vec2 p1 = line.xy;
        const vec2 p2 = line.zw + vec2(d);
        const float a1 = cellArea(p1, p2, vec2(1.0 + left, left));
        const float a2 = cellArea(p1, p2, vec2(1.0 + left, 1.0 + left));
        result += 0.5 * vec2(1.0 - a1, a2);
    }
    return result;
}

// SMAASearchDiag1 : marches « / » (contours à gauche ET au-dessus du pixel). Rend (pas, fin) : pas = pixels entiers trouvés au-delà
// de p ; fin < 0,9 : extrémité trouvée (sinon la recherche a atteint `maxSteps`). `end` : contours (gauche, dessus) du dernier lu.
vec2 searchDiag1(ivec2 p, ivec2 dir, int maxSteps, out vec2 end)
{
    float z = -1.0;
    float w = 1.0;
    end = vec2(0.0);
    while (z < float(maxSteps - 1) && w > 0.9)
    {
        z += 1.0;
        end = edgesAt(p + dir * (int(z) + 1));
        w = 0.5 * (end.x + end.y);
    }
    return vec2(z, w);
}

// SMAASearchDiag2 : marches « \ » (contour au-dessus du pixel ET à gauche de son voisin de droite). `end` : (droite, dessus).
vec2 searchDiag2(ivec2 p, ivec2 dir, int maxSteps, out vec2 end)
{
    float z = -1.0;
    float w = 1.0;
    end = vec2(0.0);
    while (z < float(maxSteps - 1) && w > 0.9)
    {
        z += 1.0;
        const ivec2 q = p + dir * (int(z) + 1);
        end = vec2(edgesAt(q + ivec2(1, 0)).r, edgesAt(q).g);
        w = 0.5 * (end.x + end.y);
    }
    return vec2(z, w);
}

// SMAACalculateDiagWeights (lectures des contours croisés : version « non optimisée » de la référence, texel par texel).
vec2 diagonalWeights(ivec2 p, vec2 e, int maxSteps)
{
    vec2 weights = vec2(0.0);
    vec2 end;
    vec4 d; // x : vers la gauche, y : vers la droite, z, w : extrémité non trouvée (>= 0,9)
    if (e.r > 0.5)
    {
        d.xz = searchDiag1(p, ivec2(-1, 1), maxSteps, end);
        d.x += end.y > 0.9 ? 1.0 : 0.0;
    }
    else
    {
        d.xz = vec2(0.0);
    }
    d.yw = searchDiag1(p, ivec2(1, -1), maxSteps, end);
    if (d.x + d.y > 2.0) // ligne d'au moins 4 pixels
    {
        const ivec2 l = p + ivec2(-int(d.x), int(d.x));
        const ivec2 r = p + ivec2(int(d.y), -int(d.y));
        const vec4 c = vec4(edgesAt(l - ivec2(1, 0)).g, edgesAt(l).r, edgesAt(r + ivec2(1, 0)).g, edgesAt(r + ivec2(1, -1)).r);
        vec2 cc = 2.0 * c.xz + c.yw;
        cc = mix(cc, vec2(0.0), step(vec2(0.9), d.zw)); // extrémité non trouvée : pas de contour croisé
        weights += areaDiag(d.xy, cc);
    }

    d.xz = searchDiag2(p, ivec2(-1, -1), maxSteps, end);
    if (leftEdge(p + ivec2(1, 0)))
    {
        d.yw = searchDiag2(p, ivec2(1, 1), maxSteps, end);
        d.y += end.y > 0.9 ? 1.0 : 0.0;
    }
    else
    {
        d.yw = vec2(0.0);
    }
    if (d.x + d.y > 2.0)
    {
        const ivec2 l = p - ivec2(int(d.x));
        const ivec2 r = p + ivec2(int(d.y));
        const vec4 c = vec4(edgesAt(l - ivec2(1, 0)).g, edgesAt(l - ivec2(0, 1)).r, edgesAt(r + ivec2(1, 0)).g, edgesAt(r + ivec2(1, 0)).r);
        vec2 cc = 2.0 * c.xz + c.yw;
        cc = mix(cc, vec2(0.0), step(vec2(0.9), d.zw));
        weights += areaDiag(d.xy, cc).yx;
    }
    return weights;
}

// ── Lignes horizontales et verticales ───────────────────────────────────────────────────────────────────────────────────

// Aire, sur le pixel [x0, x0 + 1], entre le contour (hauteur 0) et la ligne de reconstruction de la ligne [a, b] : hauteur hA en
// a, 0 au milieu, hB en b (linéaire par morceaux). x : aire du côté négatif (h < 0), y : du côté positif.
vec2 coverage(float x0, float a, float b, float hA, float hB)
{
    const float mid = 0.5 * (a + b);
    vec2 result = vec2(0.0);
    float s0 = max(x0, a);
    float s1 = min(x0 + 1.0, mid);
    if (s1 > s0 && hA != 0.0)
    {
        const float h = hA * (mid - 0.5 * (s0 + s1)) / (mid - a); // linéaire : valeur moyenne au milieu de l'intervalle
        result += (h < 0.0 ? vec2(1.0, 0.0) : vec2(0.0, 1.0)) * (s1 - s0) * abs(h);
    }
    s0 = max(x0, mid);
    s1 = min(x0 + 1.0, b);
    if (s1 > s0 && hB != 0.0)
    {
        const float h = hB * (0.5 * (s0 + s1) - mid) / (b - mid);
        result += (h < 0.0 ? vec2(1.0, 0.0) : vec2(0.0, 1.0)) * (s1 - s0) * abs(h);
    }
    return result;
}

// Forme d'une extrémité : contour croisé du côté négatif seulement (`before` : ligne ou colonne d'indice inférieur) : +1/2 ; du
// côté positif seulement : -1/2 ; aucun ou les deux : 0.
float endHeight(bool before, bool after) { return before == after ? 0.0 : (before ? 0.5 : -0.5); }

// Part du poids retirée par extrémité (SMAADetect*CornerPattern) : seule la plus proche compte (à égalité, la moitié chacune).
vec2 cornerRounding(float toStart, float toEnd)
{
    const vec2 nearest = step(vec2(toStart, toEnd), vec2(toEnd, toStart));
    return (1.0 - pc.params.z) * nearest / (nearest.x + nearest.y);
}

void main()
{
    gSize = textureSize(edgesTexture, 0);
    const ivec2 p = clamp(ivec2(uv * vec2(gSize)), ivec2(0), gSize - 1);
    const int steps = int(pc.params.x);
    const int diagonalSteps = int(pc.params.y);
    const vec2 e = edgesAt(p);
    vec4 weights = vec4(0.0);
    bool vertical = e.r > 0.5;

    if (e.g > 0.5)
    {
        const vec2 diagonal = diagonalSteps > 0 ? diagonalWeights(p, e, diagonalSteps) : vec2(0.0);
        if (diagonal.x + diagonal.y > 0.0)
        {
            weights.rg = diagonal;
            vertical = false; // priorité aux diagonales : pas de traitement vertical
        }
        else
        {
            // Contour horizontal entre la ligne p.y - 1 (« dessus ») et p.y : recherche vers la gauche puis vers la droite.
            int dl = 0;
            float hL = 0.0;
            for (int i = 0; i < steps; ++i)
            {
                const ivec2 q = p - ivec2(i, 0);
                dl = i;
                const bool up = leftEdge(q - ivec2(0, 1));
                const bool down = leftEdge(q);
                if (up || down || !topEdge(q - ivec2(1, 0)))
                {
                    hL = endHeight(up, down);
                    break;
                }
            }
            int dr = 0;
            float hR = 0.0;
            for (int i = 0; i < steps; ++i)
            {
                const ivec2 n = p + ivec2(i + 1, 0);
                dr = i;
                const bool up = leftEdge(n - ivec2(0, 1));
                const bool down = leftEdge(n);
                if (up || down || !topEdge(n))
                {
                    hR = endHeight(up, down);
                    break;
                }
            }
            const float x = float(p.x);
            const vec2 area = coverage(x, x - float(dl), x + float(dr) + 1.0, hL, hR);
            weights.r = area.x; // h < 0 : la ligne passe dans ce pixel, qui prend la couleur du dessus
            weights.g = area.y; // h > 0 : elle passe dans le pixel du dessus, qui prend la couleur de celui-ci
            // Coins : le contour croisé se prolonge sous la ligne (r) ou au-dessus du pixel du dessus (g).
            const vec2 rounding = cornerRounding(float(dl), float(dr));
            const ivec2 l = p - ivec2(dl, 0);
            const ivec2 r = p + ivec2(dr + 1, 0);
            vec2 factor = vec2(1.0);
            factor.x -= rounding.x * leftEdgeF(l + ivec2(0, 1)) + rounding.y * leftEdgeF(r + ivec2(0, 1));
            factor.y -= rounding.x * leftEdgeF(l - ivec2(0, 2)) + rounding.y * leftEdgeF(r - ivec2(0, 2));
            weights.rg *= clamp(factor, 0.0, 1.0);
        }
    }

    if (vertical)
    {
        // Contour vertical entre la colonne p.x - 1 (« gauche ») et p.x : recherche vers le haut puis vers le bas.
        int du = 0;
        float hU = 0.0;
        for (int i = 0; i < steps; ++i)
        {
            const ivec2 q = p - ivec2(0, i);
            du = i;
            const bool left = topEdge(q - ivec2(1, 0));
            const bool right = topEdge(q);
            if (left || right || !leftEdge(q - ivec2(0, 1)))
            {
                hU = endHeight(left, right);
                break;
            }
        }
        int dd = 0;
        float hD = 0.0;
        for (int i = 0; i < steps; ++i)
        {
            const ivec2 n = p + ivec2(0, i + 1);
            dd = i;
            const bool left = topEdge(n - ivec2(1, 0));
            const bool right = topEdge(n);
            if (left || right || !leftEdge(n))
            {
                hD = endHeight(left, right);
                break;
            }
        }
        const float y = float(p.y);
        const vec2 area = coverage(y, y - float(du), y + float(dd) + 1.0, hU, hD);
        weights.b = area.x;
        weights.a = area.y;
        // Coins : le contour croisé se prolonge à droite de la ligne (b) ou à gauche du pixel de gauche (a).
        const vec2 rounding = cornerRounding(float(du), float(dd));
        const ivec2 u = p - ivec2(0, du);
        const ivec2 b = p + ivec2(0, dd + 1);
        vec2 factor = vec2(1.0);
        factor.x -= rounding.x * topEdgeF(u + ivec2(1, 0)) + rounding.y * topEdgeF(b + ivec2(1, 0));
        factor.y -= rounding.x * topEdgeF(u - ivec2(2, 0)) + rounding.y * topEdgeF(b - ivec2(2, 0));
        weights.ba *= clamp(factor, 0.0, 1.0);
    }
    FragColor = weights;
}
