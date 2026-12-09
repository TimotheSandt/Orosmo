#include "Scene/valley_layout.hpp"

#include <orosmo/core/hash.hpp>
#include <orosmo/core/random.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace demo
{

namespace rd = orosmo::renderer;
using glm::vec2;
using glm::vec3;
using glm::vec4;

namespace
{

// Charte « Argile » du site (site/src/styles), convertie de sRGB en linéaire (le pipeline PBR lit des couleurs linéaires).
constexpr vec3 kClay{0.5776f, 0.1413f, 0.0497f};      // #C8693F
constexpr vec3 kClayDark{0.3916f, 0.0513f, 0.0137f};  // #A8401F
constexpr vec3 kClayLight{0.7682f, 0.3663f, 0.2270f}; // #E3A383
constexpr vec3 kMoss{0.1119f, 0.2747f, 0.1559f};      // #5E8F6E
constexpr vec3 kMossLight{0.2918f, 0.5210f, 0.3515f}; // #93BFA0
constexpr vec3 kOchre{0.7605f, 0.5089f, 0.1559f};     // #E2BD6E
constexpr vec3 kOchreDark{0.4851f, 0.2542f, 0.0331f}; // #B98A33
constexpr vec3 kCream{0.9647f, 0.9216f, 0.8632f};     // #FBF6EF
// Tons dérivés : écorce, roche, verre, pin sombre.
constexpr vec3 kBark{0.16f, 0.075f, 0.04f};
constexpr vec3 kRock{0.34f, 0.29f, 0.24f};
constexpr vec3 kGlass{0.045f, 0.035f, 0.03f};
constexpr vec3 kPine{0.055f, 0.16f, 0.095f};
constexpr vec3 kWater{0.03f, 0.075f, 0.08f};

constexpr vec3 kCameraPosition{34.0f, 22.0f, 70.0f};
constexpr vec3 kCameraTarget{-6.0f, 4.0f, -40.0f};

constexpr float kWaterLevel = 0.0f;

float clamp01(float v) { return std::min(std::max(v, 0.0f), 1.0f); }

float smoothRamp(float edge0, float edge1, float x)
{
    const float t = clamp01((x - edge0) / (edge1 - edge0));
    return t * t * (3.0f - 2.0f * t);
}

std::uint32_t mix32(std::uint32_t h)
{
    h ^= h >> 16u;
    h *= 0x7feb352du;
    h ^= h >> 15u;
    h *= 0x846ca68bu;
    h ^= h >> 16u;
    return h;
}

// Bruit de valeur (treillis haché, interpolation cubique) : entiers et + - * seulement.
class Noise
{
  public:
    explicit Noise(std::uint64_t seed) : seed_(static_cast<std::uint32_t>(seed ^ (seed >> 32u))) {}

    float lattice(int x, int z, std::uint32_t salt) const
    {
        const std::uint32_t h = mix32(static_cast<std::uint32_t>(x) * 0x9e3779b1u ^
                                      mix32(static_cast<std::uint32_t>(z) * 0x85ebca77u ^ mix32(seed_ + salt * 0xc2b2ae3du)));
        return static_cast<float>(h >> 8u) * 0x1.0p-24f;
    }

    float value(float x, float z, std::uint32_t salt) const
    {
        const float fx = std::floor(x);
        const float fz = std::floor(z);
        const int ix = static_cast<int>(fx);
        const int iz = static_cast<int>(fz);
        float tx = x - fx;
        float tz = z - fz;
        tx = tx * tx * (3.0f - 2.0f * tx);
        tz = tz * tz * (3.0f - 2.0f * tz);
        const float a = lattice(ix, iz, salt);
        const float b = lattice(ix + 1, iz, salt);
        const float c = lattice(ix, iz + 1, salt);
        const float d = lattice(ix + 1, iz + 1, salt);
        const float top = a + (b - a) * tx;
        const float bottom = c + (d - c) * tx;
        return top + (bottom - top) * tz;
    }

    float fbm(float x, float z, std::uint32_t salt, int octaves) const
    {
        float sum = 0.0f;
        float amplitude = 0.5f;
        float norm = 0.0f;
        for (int o = 0; o < octaves; ++o)
        {
            sum += amplitude * value(x, z, salt + static_cast<std::uint32_t>(o) * 101u);
            norm += amplitude;
            x *= 2.03f;
            z *= 2.03f;
            amplitude *= 0.5f;
        }
        return sum / norm;
    }

  private:
    std::uint32_t seed_;
};

// Tracé de la rivière : x en fonction de z (spline de Catmull-Rom par points choisis pour la composition), de la caméra au loin.
constexpr std::array<vec2, 9> kRiver{{{95.0f, 16.0f},
                                      {62.0f, 10.0f},
                                      {35.0f, 3.0f},
                                      {8.0f, -4.0f},
                                      {-22.0f, 2.0f},
                                      {-52.0f, -8.0f},
                                      {-88.0f, 0.0f},
                                      {-128.0f, -6.0f},
                                      {-200.0f, 0.0f}}}; // (z, x), z décroissant

float riverX(float z)
{
    const float zc = std::min(std::max(z, kRiver.back().x), kRiver.front().x);
    std::size_t i = 0;
    while (i + 2 < kRiver.size() && zc < kRiver[i + 1].x)
    {
        ++i;
    }
    const float t = (kRiver[i].x - zc) / (kRiver[i].x - kRiver[i + 1].x);
    const float p0 = kRiver[i == 0 ? 0 : i - 1].y;
    const float p1 = kRiver[i].y;
    const float p2 = kRiver[i + 1].y;
    const float p3 = kRiver[std::min(i + 2, kRiver.size() - 1)].y;
    const float t2 = t * t;
    const float t3 = t2 * t;
    return 0.5f * (2.0f * p1 + (p2 - p0) * t + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t2 + (3.0f * p1 - p0 - 3.0f * p2 + p3) * t3);
}

vec2 villageCenter() { return {riverX(6.0f) + 16.0f, 6.0f}; }

// Chemin de terre : de la colline de la caméra au village.
std::array<vec2, 4> pathPoints()
{
    const vec2 v = villageCenter();
    return {{{17.0f, 62.0f}, {15.0f, 40.0f}, {v.x + 1.0f, v.y + 20.0f}, {v.x, v.y + 6.0f}}};
}

float pathDistance(float x, float z)
{
    const auto points = pathPoints();
    float best = 1.0e9f;
    for (std::size_t i = 0; i + 1 < points.size(); ++i)
    {
        const vec2 a = points[i];
        const vec2 ab = points[i + 1] - a;
        const vec2 ap = vec2(x, z) - a;
        const float t = clamp01(glm::dot(ap, ab) / glm::dot(ab, ab));
        best = std::min(best, glm::length(ap - ab * t));
    }
    return best;
}

float heightAt(const Noise &noise, float x, float z)
{
    const float dx = std::abs(x - riverX(z));
    const float t = dx / 34.0f;
    float h = 0.9f + 26.0f * t * t / (1.0f + t * t);
    h += (noise.fbm(x / 40.0f, z / 40.0f, 11u, 4) - 0.5f) * 20.0f * smoothRamp(8.0f, 45.0f, dx);
    h += (noise.fbm(x / 9.0f, z / 9.0f, 23u, 2) - 0.5f) * 1.2f;
    if (dx < 7.0f)
    {
        const float u = 1.0f - dx / 7.0f;
        h -= 2.8f * u * u;
    }
    if (z < -105.0f)
    {
        h += (-105.0f - z) * 0.45f;
    }
    // Village : replat en pente douce vers la rivière, fondu sur 16 m.
    const vec2 v = villageCenter();
    const float village = 1.0f - smoothRamp(8.0f, 24.0f, glm::length(vec2(x, z) - v));
    const float plateau = 2.4f + (x - v.x) * 0.08f + (noise.fbm(x / 7.0f, z / 7.0f, 29u, 1) - 0.5f) * 0.4f;
    h += (plateau - h) * village;
    return h;
}

// Grille du relief : cases de 3 m, sommets décalés au hasard (facettes irrégulières).
constexpr float kCell = 3.0f;
constexpr int kCols = 112;
constexpr int kRows = 90;
constexpr float kX0 = -168.0f;
constexpr float kZ0 = -196.0f;

// Champ cultivé de la case (i, j) de la grille : -1 hors des champs, sinon sa culture (0 à 3). Une parcelle couvre 3 × 2 cases
// (9 × 6 m) et suit les facettes du relief : un patchwork de couleurs.
int fieldAtCell(const Noise &noise, int i, int j)
{
    if (i < 0 || j < 0 || i >= kCols || j >= kRows)
    {
        return -1;
    }
    const int bi = i / 3;
    const int bj = j / 2;
    const float x0 = kX0 + static_cast<float>(bi * 3) * kCell;
    const float z0 = kZ0 + static_cast<float>(bj * 2) * kCell;
    const float x1 = x0 + 3.0f * kCell;
    const float z1 = z0 + 2.0f * kCell;
    const float cx = (x0 + x1) * 0.5f;
    const float cz = (z0 + z1) * 0.5f;
    const float dx = std::abs(cx - riverX(cz));
    if (dx < 10.0f || dx > 46.0f || cz < -100.0f || cz > 50.0f || glm::length(vec2(cx, cz) - villageCenter()) < 15.0f || pathDistance(cx, cz) < 4.0f)
    {
        return -1;
    }
    const float h00 = heightAt(noise, x0, z0);
    const float h10 = heightAt(noise, x1, z0);
    const float h01 = heightAt(noise, x0, z1);
    const float h11 = heightAt(noise, x1, z1);
    if (std::max(std::max(h00, h10), std::max(h01, h11)) - std::min(std::min(h00, h10), std::min(h01, h11)) > 3.6f)
    {
        return -1; // trop en pente pour un champ
    }
    if (noise.lattice(bi, bj, 61u) > 0.62f)
    {
        return -1;
    }
    return static_cast<int>(noise.lattice(bi, bj, 67u) * 4.0f);
}

int fieldKind(const Noise &noise, float x, float z)
{
    const float fi = std::floor((x - kX0) / kCell);
    const float fj = std::floor((z - kZ0) / kCell);
    return fieldAtCell(noise, static_cast<int>(fi), static_cast<int>(fj));
}

vec3 fieldColor(int kind)
{
    switch (kind)
    {
    case 0:
        return kOchre;
    case 1:
        return kOchreDark * 1.2f;
    case 2:
        return (kClayLight + (kClay - kClayLight) * 0.35f) * 0.75f;
    default:
        return kMossLight * 1.1f;
    }
}

// Brume peinte : l'albédo glisse vers la couleur de la brume avec la distance à la caméra de départ.
struct Haze
{
    vec3 origin{0.0f};
    vec3 color{0.0f};
    float start = 0.0f;
    float end = 1.0f;
    float amount = 0.0f;

    vec3 apply(const vec3 &albedo, const vec3 &p) const
    {
        const float f = amount * clamp01((glm::length(p - origin) - start) / (end - start));
        return albedo + (color - albedo) * f;
    }
};

// Facettes planes : trois sommets par triangle, normale de la face.
class Painter
{
  public:
    Painter(rd::MeshBuilder &builder, const Haze *haze) : builder_(&builder), haze_(haze) {}

    void tri(const vec3 &a, const vec3 &b, const vec3 &c, const vec3 &color)
    {
        const vec3 cross = glm::cross(b - a, c - a);
        const float len2 = glm::dot(cross, cross);
        if (!(len2 > 1.0e-12f))
        {
            return; // triangle dégénéré : aucune normale
        }
        const vec3 n = cross / std::sqrt(len2);
        const vec3 shaded = haze_ != nullptr ? haze_->apply(color, (a + b + c) / 3.0f) : color;
        const vec4 rgba(shaded, 1.0f);
        const std::uint32_t i0 = builder_->addVertex({a, n, vec2(0.0f), rgba});
        const std::uint32_t i1 = builder_->addVertex({b, n, vec2(0.0f), rgba});
        const std::uint32_t i2 = builder_->addVertex({c, n, vec2(0.0f), rgba});
        builder_->addTriangle(i0, i1, i2);
    }

    // Triangle tourné vers `outside` (centre de l'objet) : l'ordre des sommets est corrigé au besoin.
    void triOutward(const vec3 &a, const vec3 &b, const vec3 &c, const vec3 &center, const vec3 &color)
    {
        const vec3 n = glm::cross(b - a, c - a);
        if (glm::dot(n, (a + b + c) / 3.0f - center) < 0.0f)
        {
            tri(a, c, b, color);
        }
        else
        {
            tri(a, b, c, color);
        }
    }

    void quad(const vec3 &a, const vec3 &b, const vec3 &c, const vec3 &d, const vec3 &color)
    {
        tri(a, b, c, color);
        tri(a, c, d, color);
    }

  private:
    rd::MeshBuilder *builder_;
    const Haze *haze_;
};

// Directions unitaires d'un hexagone (cosinus et sinus de k × 60°), sans trigonométrie.
std::array<vec2, 6> hexagon(const vec2 &rotation)
{
    const float s = std::sqrt(3.0f) * 0.5f;
    const std::array<vec2, 6> base{{{1.0f, 0.0f}, {0.5f, s}, {-0.5f, s}, {-1.0f, 0.0f}, {-0.5f, -s}, {0.5f, -s}}};
    std::array<vec2, 6> out{};
    for (std::size_t k = 0; k < base.size(); ++k)
    {
        // Produit de nombres complexes : rotation de l'hexagone par `rotation` (unitaire).
        out[k] = {base[k].x * rotation.x - base[k].y * rotation.y, base[k].x * rotation.y + base[k].y * rotation.x};
    }
    return out;
}

// Direction unitaire tirée au hasard dans le plan (rejet dans le disque, puis normalisation).
vec2 randomDirection(orosmo::core::Random &rng)
{
    for (;;)
    {
        // Tirages nommés, dans un ordre écrit : l'ordre d'évaluation des arguments d'un appel n'est pas fixé par le C++
        // (GCC x86-64 : de droite à gauche ; Clang, GCC aarch64 et MinGW : autre), et la vallée doit être la même partout.
        // Ordre gardé : celui de GCC x86-64, pour garder la vallée des captures (empreinte kDayFingerprint inchangée).
        const float y = rng.range(-1.0f, 1.0f);
        const float x = rng.range(-1.0f, 1.0f);
        const vec2 v(x, y);
        const float len2 = glm::dot(v, v);
        if (len2 > 0.04f && len2 <= 1.0f)
        {
            return v / std::sqrt(len2);
        }
    }
}

vec3 jitterColor(const vec3 &c, orosmo::core::Random &rng, float amount) { return c * (1.0f - amount + 2.0f * amount * rng.nextFloat()); }

// Icosaèdre unitaire (12 sommets, 20 faces).
const std::array<vec3, 12> &icosahedronVertices()
{
    static const std::array<vec3, 12> vertices = []
    {
        const float phi = (1.0f + std::sqrt(5.0f)) * 0.5f;
        std::array<vec3, 12> v{{{-1, phi, 0},
                                {1, phi, 0},
                                {-1, -phi, 0},
                                {1, -phi, 0},
                                {0, -1, phi},
                                {0, 1, phi},
                                {0, -1, -phi},
                                {0, 1, -phi},
                                {phi, 0, -1},
                                {phi, 0, 1},
                                {-phi, 0, -1},
                                {-phi, 0, 1}}};
        for (vec3 &p : v)
        {
            p = p / std::sqrt(glm::dot(p, p));
        }
        return v;
    }();
    return vertices;
}

constexpr std::array<std::array<std::uint8_t, 3>, 20> kIcosahedronFaces{{{0, 11, 5}, {0, 5, 1},  {0, 1, 7},   {0, 7, 10}, {0, 10, 11},
                                                                         {1, 5, 9},  {5, 11, 4}, {11, 10, 2}, {10, 7, 6}, {7, 1, 8},
                                                                         {3, 9, 4},  {3, 4, 2},  {3, 2, 6},   {3, 6, 8},  {3, 8, 9},
                                                                         {4, 9, 5},  {2, 4, 11}, {6, 2, 10},  {8, 6, 7},  {9, 8, 1}}};

// Bloc irrégulier (feuillage rond, rocher) : icosaèdre aux sommets déplacés, une couleur un peu différente par face.
void addBlob(Painter &paint, const vec3 &center, const vec3 &radii, float roughness, const vec3 &color, float colorJitter,
             orosmo::core::Random &rng)
{
    std::array<vec3, 12> p{};
    for (std::size_t i = 0; i < p.size(); ++i)
    {
        const float k = 1.0f - roughness + 2.0f * roughness * rng.nextFloat();
        p[i] = center + icosahedronVertices()[i] * radii * k;
    }
    for (const auto &f : kIcosahedronFaces)
    {
        paint.triOutward(p[f[0]], p[f[1]], p[f[2]], center, jitterColor(color, rng, colorJitter));
    }
}

// Prisme hexagonal vertical (tronc, dalle) : base en `base`, face du dessus, sans face du dessous.
void addPrism(Painter &paint, const vec3 &base, float radius, float height, const vec2 &rotation, const vec3 &color)
{
    const auto ring = hexagon(rotation);
    const vec3 top = base + vec3(0.0f, height, 0.0f);
    const vec3 inside = base + vec3(0.0f, height * 0.5f, 0.0f);
    for (std::size_t k = 0; k < ring.size(); ++k)
    {
        const vec2 a = ring[k] * radius;
        const vec2 b = ring[(k + 1) % ring.size()] * radius;
        const vec3 a0 = base + vec3(a.x, 0.0f, a.y);
        const vec3 b0 = base + vec3(b.x, 0.0f, b.y);
        const vec3 a1 = top + vec3(a.x, 0.0f, a.y);
        const vec3 b1 = top + vec3(b.x, 0.0f, b.y);
        paint.triOutward(a0, b0, b1, inside, color);
        paint.triOutward(a0, b1, a1, inside, color);
        paint.triOutward(a1, b1, top, inside, color * 1.05f);
    }
}

// Cône hexagonal (étage de sapin) avec sa face du dessous.
void addCone(Painter &paint, const vec3 &base, float radius, float height, const vec2 &rotation, const vec3 &color, orosmo::core::Random &rng)
{
    const auto ring = hexagon(rotation);
    const vec3 apex = base + vec3(0.0f, height, 0.0f);
    const vec3 center = base + vec3(0.0f, height * 0.3f, 0.0f);
    for (std::size_t k = 0; k < ring.size(); ++k)
    {
        const vec2 a = ring[k] * radius;
        const vec2 b = ring[(k + 1) % ring.size()] * radius;
        const vec3 pa = base + vec3(a.x, 0.0f, a.y);
        const vec3 pb = base + vec3(b.x, 0.0f, b.y);
        paint.triOutward(pa, pb, apex, center, jitterColor(color, rng, 0.06f));
        paint.triOutward(pa, pb, base, center, color * 0.6f);
    }
}

enum class TreeKind : std::uint8_t
{
    kPine,
    kRound,
};

void addTree(Painter &paint, const vec3 &base, float scale, TreeKind kind, const vec3 &foliage, orosmo::core::Random &rng)
{
    const vec2 rotation = randomDirection(rng);
    if (kind == TreeKind::kPine)
    {
        addPrism(paint, base - vec3(0.0f, 0.3f, 0.0f), 0.22f * scale, 1.2f * scale, rotation, kBark);
        addCone(paint, base + vec3(0.0f, 0.7f * scale, 0.0f), 1.45f * scale, 2.5f * scale, rotation, foliage, rng);
        const vec2 r2(rotation.y, -rotation.x);
        addCone(paint, base + vec3(0.0f, 1.9f * scale, 0.0f), 1.1f * scale, 2.2f * scale, r2, foliage * 1.08f, rng);
        addCone(paint, base + vec3(0.0f, 3.0f * scale, 0.0f), 0.75f * scale, 2.0f * scale, rotation, foliage * 1.15f, rng);
        return;
    }
    addPrism(paint, base - vec3(0.0f, 0.3f, 0.0f), 0.24f * scale, 1.9f * scale, rotation, kBark);
    const vec3 center = base + vec3(0.0f, 2.9f * scale, 0.0f);
    addBlob(paint, center, vec3(1.55f, 1.4f, 1.55f) * scale, 0.16f, foliage, 0.07f, rng);
}

// Maison : murs crème, toit à deux pans de terre cuite qui déborde, pignons, cheminée, porte ; fenêtres allumées (une sur trois
// reste éteinte) dans `glow`.
void addHouse(Painter &paint, Painter &glow, const Noise &noise, const vec2 &center, const vec2 &axis, float length, float width,
              float wallHeight, const vec3 &roofColor, const vec3 &wallColor, orosmo::core::Random &rng)
{
    const vec3 u(axis.x, 0.0f, axis.y);  // sens du faîtage
    const vec3 v(-axis.y, 0.0f, axis.x); // façade
    const float hl = length * 0.5f;
    const float hw = width * 0.5f;
    float ground = 1.0e9f;
    for (const float su : {-1.0f, 1.0f})
    {
        for (const float sv : {-1.0f, 1.0f})
        {
            const vec2 c = center + axis * (su * hl) + vec2(-axis.y, axis.x) * (sv * hw);
            ground = std::min(ground, heightAt(noise, c.x, c.y));
        }
    }
    const vec3 base(center.x, ground - 0.4f, center.y);
    const float eave = ground + wallHeight;
    const float ridge = eave + width * 0.55f;
    auto at = [&](float a, float b, float y) { return vec3(base.x, y, base.z) + u * a + v * b; };
    const float y0 = base.y;
    // Murs.
    paint.quad(at(-hl, hw, y0), at(hl, hw, y0), at(hl, hw, eave), at(-hl, hw, eave), wallColor);
    paint.quad(at(hl, -hw, y0), at(-hl, -hw, y0), at(-hl, -hw, eave), at(hl, -hw, eave), wallColor * 0.97f);
    paint.quad(at(hl, hw, y0), at(hl, -hw, y0), at(hl, -hw, eave), at(hl, hw, eave), wallColor * 0.95f);
    paint.quad(at(-hl, -hw, y0), at(-hl, hw, y0), at(-hl, hw, eave), at(-hl, -hw, eave), wallColor * 0.95f);
    // Pignons.
    paint.tri(at(hl, hw, eave), at(hl, -hw, eave), at(hl, 0.0f, ridge), wallColor * 0.95f);
    paint.tri(at(-hl, -hw, eave), at(-hl, hw, eave), at(-hl, 0.0f, ridge), wallColor * 0.95f);
    // Toit (débord de 0,35 m), deux faces par pan pour qu'il soit opaque dessous aussi.
    const float o = 0.35f;
    const float drop = o * 0.55f / 0.5f;
    const vec3 r0 = at(-hl - o, 0.0f, ridge + 0.05f);
    const vec3 r1 = at(hl + o, 0.0f, ridge + 0.05f);
    const vec3 e0 = at(-hl - o, hw + o, eave - drop);
    const vec3 e1 = at(hl + o, hw + o, eave - drop);
    const vec3 f0 = at(-hl - o, -hw - o, eave - drop);
    const vec3 f1 = at(hl + o, -hw - o, eave - drop);
    paint.quad(e0, e1, r1, r0, roofColor);
    paint.quad(e0, r0, r1, e1, roofColor * 0.5f);
    paint.quad(f1, f0, r0, r1, roofColor * 0.88f);
    paint.quad(f1, r1, r0, f0, roofColor * 0.5f);
    // Cheminée.
    const float ca = hl * 0.45f;
    const float cb = -hw * 0.35f;
    const float cy = ridge - 0.3f;
    const float s = 0.28f;
    const vec3 chimney = kClayDark * 0.8f;
    paint.quad(at(ca - s, cb + s, eave), at(ca + s, cb + s, eave), at(ca + s, cb + s, cy + 1.0f), at(ca - s, cb + s, cy + 1.0f), chimney);
    paint.quad(at(ca + s, cb - s, eave), at(ca - s, cb - s, eave), at(ca - s, cb - s, cy + 1.0f), at(ca + s, cb - s, cy + 1.0f), chimney);
    paint.quad(at(ca + s, cb + s, eave), at(ca + s, cb - s, eave), at(ca + s, cb - s, cy + 1.0f), at(ca + s, cb + s, cy + 1.0f), chimney);
    paint.quad(at(ca - s, cb - s, eave), at(ca - s, cb + s, eave), at(ca - s, cb + s, cy + 1.0f), at(ca - s, cb - s, cy + 1.0f), chimney);
    paint.quad(at(ca - s, cb + s, cy + 1.0f), at(ca + s, cb + s, cy + 1.0f), at(ca + s, cb - s, cy + 1.0f), at(ca - s, cb - s, cy + 1.0f), chimney);
    // Porte (façade +v) et fenêtres (deux par façade longue, une par pignon), décollées de 4 cm du mur.
    const float lift = 0.04f;
    paint.quad(at(-0.45f, hw + lift, ground), at(0.45f, hw + lift, ground), at(0.45f, hw + lift, ground + 1.7f),
               at(-0.45f, hw + lift, ground + 1.7f), kClayDark * 0.45f);
    const float wy0 = ground + wallHeight * 0.45f;
    const float wy1 = wy0 + 0.75f;
    auto window = [&](const vec3 &c, const vec3 &along)
    {
        const bool lit = rng.nextFloat() < 0.7f;
        Painter &target = lit ? glow : paint;
        target.quad(c - along * 0.32f + vec3(0.0f, wy0, 0.0f), c + along * 0.32f + vec3(0.0f, wy0, 0.0f), c + along * 0.32f + vec3(0.0f, wy1, 0.0f),
                    c - along * 0.32f + vec3(0.0f, wy1, 0.0f), kGlass);
    };
    for (const float a : {-hl * 0.55f, hl * 0.55f})
    {
        window(vec3(base.x, 0.0f, base.z) + u * a + v * (hw + lift), u);
        window(vec3(base.x, 0.0f, base.z) + u * a - v * (hw + lift), -u);
    }
    window(vec3(base.x, 0.0f, base.z) + u * (hl + lift), -v);
    window(vec3(base.x, 0.0f, base.z) - u * (hl + lift), v);
}

// Couleur du ciel dans la direction unitaire `d`.
vec3 skyColor(const ValleyLighting &l, const vec3 &d)
{
    const float e = std::sqrt(clamp01(d.y));
    vec3 c = l.skyHorizon + (l.skyZenith - l.skyHorizon) * smoothRamp(0.05f, 0.75f, e);
    float s = std::max(glm::dot(d, l.toSun), 0.0f);
    s *= s; // puissances entières par carrés successifs
    s *= s;
    s *= s; // s^8
    const float wide = s;
    s *= s;
    s *= s;
    s *= s; // s^64
    const float horizonBand = 1.0f - smoothRamp(0.0f, 0.35f, d.y < 0.0f ? 0.0f : d.y);
    return c + l.sunGlow * (0.55f * wide * horizonBand + 1.6f * s);
}

void addSky(rd::MeshBuilder &builder, const ValleyLighting &l)
{
    // Coupole : octaèdre subdivisé 5 fois, sommets ramenés sur la sphère ; on garde ce qui est au-dessus de -8° environ.
    constexpr float kRadius = 760.0f;
    struct Tri
    {
        vec3 a, b, c;
    };
    std::vector<Tri> tris;
    const std::array<vec3, 6> o{{{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}}};
    for (const int top : {2, 3})
    {
        const std::array<int, 4> ring{0, 4, 1, 5};
        for (std::size_t k = 0; k < 4; ++k)
        {
            tris.push_back({o[static_cast<std::size_t>(top)], o[static_cast<std::size_t>(ring[k])], o[static_cast<std::size_t>(ring[(k + 1) % 4])]});
        }
    }
    auto unit = [](const vec3 &p) { return p / std::sqrt(glm::dot(p, p)); };
    for (int level = 0; level < 5; ++level)
    {
        std::vector<Tri> next;
        next.reserve(tris.size() * 4);
        for (const Tri &t : tris)
        {
            const vec3 ab = unit((t.a + t.b) * 0.5f);
            const vec3 bc = unit((t.b + t.c) * 0.5f);
            const vec3 ca = unit((t.c + t.a) * 0.5f);
            next.push_back({t.a, ab, ca});
            next.push_back({ab, t.b, bc});
            next.push_back({ca, bc, t.c});
            next.push_back({ab, bc, ca});
        }
        tris = std::move(next);
    }
    const vec3 center = kCameraPosition;
    for (const Tri &t : tris)
    {
        if (t.a.y < -0.14f || t.b.y < -0.14f || t.c.y < -0.14f)
        {
            continue;
        }
        const std::array<vec3, 3> d{t.a, t.b, t.c};
        std::array<std::uint32_t, 3> idx{};
        for (std::size_t k = 0; k < 3; ++k)
        {
            idx[k] = builder.addVertex({center + d[k] * kRadius, -d[k], vec2(0.0f), vec4(skyColor(l, d[k]), 1.0f)});
        }
        builder.addTriangle(idx[0], idx[1], idx[2]);
    }
    // Disque du soleil (octogone) devant la coupole.
    if (l.toSun.y > -0.05f)
    {
        const vec3 a = unit(glm::cross(l.toSun, vec3(0.0f, 1.0f, 0.0f)));
        const vec3 b = glm::cross(a, l.toSun);
        const vec3 c = center + l.toSun * (kRadius * 0.95f);
        const float r = kRadius * 0.024f;
        const float h = std::sqrt(0.5f);
        const std::array<vec2, 8> oct{{{1, 0}, {h, h}, {0, 1}, {-h, h}, {-1, 0}, {-h, -h}, {0, -1}, {h, -h}}};
        const std::uint32_t mid = builder.addVertex({c, -l.toSun, vec2(0.0f), vec4(l.sunDisc, 1.0f)});
        for (std::size_t k = 0; k < oct.size(); ++k)
        {
            const vec2 p = oct[k];
            const vec2 q = oct[(k + 1) % oct.size()];
            const std::uint32_t i1 = builder.addVertex({c + (a * p.x + b * p.y) * r, -l.toSun, vec2(0.0f), vec4(l.sunDisc, 1.0f)});
            const std::uint32_t i2 = builder.addVertex({c + (a * q.x + b * q.y) * r, -l.toSun, vec2(0.0f), vec4(l.sunDisc, 1.0f)});
            builder.addTriangle(mid, i1, i2);
        }
    }
}

// Crêtes lointaines : bandes de facettes sur un arc autour de la caméra, éclairage et brume calculés (matériau sans éclairage).
void addRidges(rd::MeshBuilder &builder, const Noise &noise, const ValleyLighting &l)
{
    struct Layer
    {
        float distance;
        float base;
        float amplitude;
        vec3 albedo;
        float haze;
        std::uint32_t salt;
    };
    const std::array<Layer, 2> layers{{{300.0f, 4.0f, 62.0f, kMoss * 0.8f, 0.45f, 71u}, {450.0f, 20.0f, 115.0f, vec3(0.22f, 0.25f, 0.36f), 0.62f, 79u}}};
    const vec3 cam = kCameraPosition;
    for (const Layer &layer : layers)
    {
        constexpr int kSegments = 110;
        auto ridge = [&](float t)
        {
            float h = 0.0f;
            float amp = 0.55f;
            float freq = 2.2f;
            for (int o = 0; o < 3; ++o)
            {
                const float n = noise.value(t * freq, 0.5f + static_cast<float>(o) * 7.0f, layer.salt);
                h += amp * (1.0f - std::abs(2.0f * n - 1.0f));
                amp *= 0.45f;
                freq *= 2.3f;
            }
            return layer.base + layer.amplitude * h;
        };
        auto point = [&](float t, float distance, float y)
        {
            const vec3 d(t, 0.0f, -1.0f);
            const vec3 dir = d / std::sqrt(glm::dot(d, d));
            return vec3(cam.x, 0.0f, cam.z) + dir * distance + vec3(0.0f, y, 0.0f);
        };
        std::vector<std::array<vec3, 3>> columns;
        for (int i = 0; i <= kSegments; ++i)
        {
            const float t = -2.4f + 4.8f * static_cast<float>(i) / static_cast<float>(kSegments);
            const float r = ridge(t);
            const float jitter = (noise.lattice(i, 3, layer.salt) - 0.5f) * 0.25f;
            columns.push_back({point(t, layer.distance - 40.0f, -40.0f), point(t + 0.01f, layer.distance - 14.0f, r * (0.5f + jitter)),
                               point(t, layer.distance, r)});
        }
        auto face = [&](const vec3 &a, const vec3 &b, const vec3 &c)
        {
            vec3 n = glm::cross(b - a, c - a);
            const float len2 = glm::dot(n, n);
            if (!(len2 > 1.0e-12f))
            {
                return;
            }
            n = n / std::sqrt(len2);
            const vec3 centroid = (a + b + c) / 3.0f;
            if (glm::dot(n, cam - centroid) < 0.0f)
            {
                n = -n;
            }
            const vec3 light = l.ambientColor * l.ambientStrength + l.skyFillColor * (l.skyFillIntensity * std::max(n.y, 0.0f)) +
                               l.sunColor * (l.sunIntensity * std::max(glm::dot(n, l.toSun), 0.0f));
            const vec3 lit = layer.albedo * light;
            const vec3 horizon = skyColor(l, (centroid - cam) / std::sqrt(glm::dot(centroid - cam, centroid - cam)));
            const vec3 color = lit + (horizon - lit) * layer.haze;
            const vec4 rgba(color, 1.0f);
            const std::uint32_t i0 = builder.addVertex({a, n, vec2(0.0f), rgba});
            const std::uint32_t i1 = builder.addVertex({b, n, vec2(0.0f), rgba});
            const std::uint32_t i2 = builder.addVertex({c, n, vec2(0.0f), rgba});
            builder.addTriangle(i0, i1, i2);
        };
        for (std::size_t i = 0; i + 1 < columns.size(); ++i)
        {
            for (std::size_t row = 0; row < 2; ++row)
            {
                face(columns[i][row], columns[i + 1][row], columns[i + 1][row + 1]);
                face(columns[i][row], columns[i + 1][row + 1], columns[i][row + 1]);
            }
        }
    }
}

} // namespace

ValleyLighting valleyLighting(ValleyMood mood)
{
    ValleyLighting l;
    auto unit = [](const vec3 &p) { return p / std::sqrt(glm::dot(p, p)); };
    if (mood == ValleyMood::kDay)
    {
        // Fin d'après-midi : soleil bas à gauche, un peu derrière la caméra (élévation 19°), ombres longues vers la droite.
        l.toSun = unit(vec3(-0.62f, 0.36f, 0.70f));
        l.sunColor = {1.0f, 0.86f, 0.68f};
        l.sunIntensity = 3.8f;
        l.ambientColor = {0.60f, 0.68f, 0.82f};
        l.ambientStrength = 0.26f;
        l.skyFillColor = {0.55f, 0.68f, 0.90f};
        l.skyFillIntensity = 0.30f;
        l.skyZenith = vec3(0.12f, 0.32f, 0.70f) * 1.5f;
        l.skyHorizon = vec3(0.95f, 0.86f, 0.74f) * 1.35f;
        l.sunGlow = vec3(1.0f, 0.75f, 0.45f) * 1.2f;
        l.sunDisc = vec3(1.0f, 0.92f, 0.78f) * 30.0f;
        l.haze = {0.62f, 0.66f, 0.74f};
        l.hazeStart = 110.0f;
        l.hazeEnd = 330.0f;
        l.hazeMax = 0.28f;
        l.waterGlow = vec3(0.05f, 0.09f, 0.13f);
        return l;
    }
    // Crépuscule : soleil posé sur les crêtes en face (élévation 8°), ciel orange vers le violet, lumières allumées.
    l.toSun = unit(vec3(-0.25f, 0.14f, -0.96f));
    l.sunColor = {1.0f, 0.50f, 0.22f};
    l.sunIntensity = 2.6f;
    l.ambientColor = {0.42f, 0.36f, 0.60f};
    l.ambientStrength = 0.22f;
    l.skyFillColor = {0.45f, 0.38f, 0.75f};
    l.skyFillIntensity = 0.22f;
    l.skyZenith = vec3(0.16f, 0.09f, 0.26f) * 1.2f;
    l.skyHorizon = vec3(1.0f, 0.34f, 0.10f) * 1.15f;
    l.sunGlow = vec3(1.0f, 0.42f, 0.12f) * 4.0f;
    l.sunDisc = vec3(1.0f, 0.70f, 0.40f) * 60.0f;
    l.haze = {0.62f, 0.32f, 0.30f};
    l.hazeStart = 60.0f;
    l.hazeEnd = 300.0f;
    l.hazeMax = 0.5f;
    l.waterGlow = vec3(0.07f, 0.022f, 0.012f);
    l.glow = vec3(1.0f, 0.52f, 0.18f) * 14.0f;
    l.lanternColor = {1.0f, 0.58f, 0.26f};
    l.lanternIntensity = 4.0f;
    l.lanternRange = 10.0f;
    return l;
}

glm::vec3 valleyCameraPosition() { return kCameraPosition; }
glm::vec3 valleyCameraTarget() { return kCameraTarget; }

float valleyHeight(float x, float z, std::uint64_t seed)
{
    const Noise noise(seed);
    return heightAt(noise, x, z);
}

ValleyGeometry buildValley(ValleyMood mood, std::uint64_t seed)
{
    const ValleyLighting light = valleyLighting(mood);
    const Noise noise(seed);
    orosmo::core::Random rng(seed, 0x76616c6cu); // flux « vall »
    ValleyGeometry g;
    g.ground.setName("valley.ground");
    g.props.setName("valley.props");
    g.water.setName("valley.water");
    g.glow.setName("valley.glow");
    g.backdrop.setName("valley.backdrop");
    const Haze haze{kCameraPosition, light.haze, light.hazeStart, light.hazeEnd, light.hazeMax};
    Painter ground(g.ground, &haze);
    Painter props(g.props, &haze);
    Painter glow(g.glow, nullptr);
    Painter water(g.water, nullptr);

    // Relief : grille de 3 m aux sommets décalés (facettes irrégulières), diagonale tirée par case.
    std::vector<vec3> grid(static_cast<std::size_t>((kCols + 1) * (kRows + 1)));
    for (int j = 0; j <= kRows; ++j)
    {
        for (int i = 0; i <= kCols; ++i)
        {
            const bool border = i == 0 || j == 0 || i == kCols || j == kRows;
            const float jx = border ? 0.0f : (noise.lattice(i, j, 31u) - 0.5f) * 1.7f;
            const float jz = border ? 0.0f : (noise.lattice(i, j, 37u) - 0.5f) * 1.7f;
            const float x = kX0 + static_cast<float>(i) * kCell + jx;
            const float z = kZ0 + static_cast<float>(j) * kCell + jz;
            grid[static_cast<std::size_t>(j * (kCols + 1) + i)] = {x, heightAt(noise, x, z), z};
        }
    }
    auto groundTri = [&](const vec3 &a, const vec3 &b, const vec3 &c, int field)
    {
        const vec3 centroid = (a + b + c) / 3.0f;
        const vec3 cr = glm::cross(b - a, c - a);
        const float ny = cr.y / std::sqrt(glm::dot(cr, cr));
        const float slope = 1.0f - ny;
        const float dx = std::abs(centroid.x - riverX(centroid.z));
        vec3 color;
        if (centroid.y < 0.45f && dx < 10.0f)
        {
            color = (kOchre + (kCream - kOchre) * 0.45f) * 0.78f; // berges et lit de la rivière
        }
        else if (slope > 0.3f)
        {
            color = kRock * (0.9f + 0.2f * noise.fbm(centroid.x / 6.0f, centroid.z / 6.0f, 43u, 1));
        }
        else
        {
            const float g0 = noise.fbm(centroid.x / 26.0f, centroid.z / 26.0f, 51u, 3);
            color = kMoss + (kMossLight - kMoss) * smoothRamp(0.3f, 0.75f, g0);
            const float dry = smoothRamp(12.0f, 30.0f, centroid.y) * 0.28f;
            color = color + ((kOchre + kMossLight) * 0.5f - color) * dry;
            if (field >= 0)
            {
                color = fieldColor(field);
            }
        }
        ground.tri(a, b, c, jitterColor(color, rng, 0.05f));
    };
    for (int j = 0; j < kRows; ++j)
    {
        for (int i = 0; i < kCols; ++i)
        {
            const vec3 &p00 = grid[static_cast<std::size_t>(j * (kCols + 1) + i)];
            const vec3 &p10 = grid[static_cast<std::size_t>(j * (kCols + 1) + i + 1)];
            const vec3 &p01 = grid[static_cast<std::size_t>((j + 1) * (kCols + 1) + i)];
            const vec3 &p11 = grid[static_cast<std::size_t>((j + 1) * (kCols + 1) + i + 1)];
            // Anti-horaire vu d'en haut (+y) : z croît vers la caméra.
            const int field = fieldAtCell(noise, i, j);
            if (noise.lattice(i, j, 41u) < 0.5f)
            {
                groundTri(p00, p01, p11, field);
                groundTri(p00, p11, p10, field);
            }
            else
            {
                groundTri(p00, p01, p10, field);
                groundTri(p10, p01, p11, field);
            }
        }
    }

    // Rivière : facettes de 4 m à peine ondulées, là où le lit passe sous l'eau.
    constexpr float kWaterCell = 4.0f;
    for (int j = 0; j < 66; ++j)
    {
        for (int i = 0; i < 84; ++i)
        {
            const float x0 = kX0 + static_cast<float>(i) * kWaterCell;
            const float z0 = kZ0 + static_cast<float>(j) * kWaterCell;
            const float x1 = x0 + kWaterCell;
            const float z1 = z0 + kWaterCell;
            if (std::min(std::min(heightAt(noise, x0, z0), heightAt(noise, x1, z0)), std::min(heightAt(noise, x0, z1), heightAt(noise, x1, z1))) > 0.15f)
            {
                continue;
            }
            auto w = [&](int ii, int jj, float x, float z)
            { return vec3(x, kWaterLevel + (noise.lattice(ii, jj, 53u) - 0.5f) * 0.12f, z); };
            const vec3 a = w(i, j, x0, z0);
            const vec3 b = w(i + 1, j, x1, z0);
            const vec3 c = w(i, j + 1, x0, z1);
            const vec3 d = w(i + 1, j + 1, x1, z1);
            water.tri(a, c, d, kWater);
            water.tri(a, d, b, kWater);
        }
    }

    // Village : maisons posées autour du centre, faîtage à peu près parallèle à la rivière.
    const vec2 village = villageCenter();
    const std::array<vec2, 9> houseSpots{{{-6.0f, -2.0f}, {1.0f, -7.0f}, {7.5f, -1.0f}, {-1.5f, 5.0f}, {6.0f, 7.0f}, {-8.5f, 7.5f}, {11.0f, -9.0f}, {-3.0f, -12.0f}, {13.0f, 4.0f}}};
    for (const vec2 &spot : houseSpots)
    {
        // Tirages nommés dans l'ordre de GCC x86-64 (voir randomDirection).
        const float axisY = rng.range(-0.2f, 0.2f);
        const float axisX = rng.range(-0.35f, 0.35f);
        const vec2 axis = glm::normalize(vec2(0.25f, -1.0f) + vec2(axisX, axisY));
        const bool dark = rng.nextFloat() < 0.4f;
        const vec3 roof = dark ? kClayDark : kClay;
        const vec3 wall = rng.nextFloat() < 0.75f ? kCream : (kCream + (kClayLight - kCream) * 0.4f);
        const float wallHeight = rng.range(2.4f, 3.0f);
        const float width = rng.range(3.2f, 4.0f);
        const float length = rng.range(4.2f, 6.0f);
        const float offsetY = rng.range(-0.8f, 0.8f);
        const float offsetX = rng.range(-0.8f, 0.8f);
        addHouse(props, glow, noise, village + spot + vec2(offsetX, offsetY), axis, length, width, wallHeight, roof, wall, rng);
        ++g.houses;
    }

    // Chemin : dalles plates semées le long du tracé.
    {
        const auto points = pathPoints();
        for (std::size_t i = 0; i + 1 < points.size(); ++i)
        {
            const vec2 a = points[i];
            const vec2 ab = points[i + 1] - a;
            const float len = glm::length(ab);
            const vec2 dir = ab / len;
            const vec2 normal(-dir.y, dir.x);
            for (float s = 0.0f; s < len; s += 1.25f)
            {
                const vec2 p = a + dir * s + normal * rng.range(-0.35f, 0.35f);
                const float r = rng.range(0.38f, 0.55f);
                const vec3 stone = jitterColor(kCream * 0.62f + kOchre * 0.12f, rng, 0.08f);
                const vec2 turn = randomDirection(rng);
                addPrism(props, {p.x, heightAt(noise, p.x, p.y) - 0.12f, p.y}, r, 0.3f, turn, stone);
            }
        }
    }

    // Lanternes le long du chemin, en quinconce.
    {
        const auto points = pathPoints();
        float carry = 4.0f;
        int side = 1;
        for (std::size_t i = 0; i + 1 < points.size(); ++i)
        {
            const vec2 a = points[i];
            const vec2 ab = points[i + 1] - a;
            const float len = glm::length(ab);
            const vec2 dir = ab / len;
            const vec2 normal(-dir.y, dir.x);
            for (float s = carry; s < len; s += 11.0f)
            {
                const vec2 p = a + dir * s + normal * (2.1f * static_cast<float>(side));
                side = -side;
                const float h = heightAt(noise, p.x, p.y);
                const vec3 foot(p.x, h - 0.3f, p.y);
                const float post = 0.07f;
                const float top = 2.0f;
                const vec3 dark = kBark * 0.8f;
                const vec3 x(post, 0.0f, 0.0f);
                const vec3 z(0.0f, 0.0f, post);
                const vec3 up(0.0f, top + 0.3f, 0.0f);
                props.quad(foot - x + z, foot + x + z, foot + x + z + up, foot - x + z + up, dark);
                props.quad(foot + x - z, foot - x - z, foot - x - z + up, foot + x - z + up, dark);
                props.quad(foot + x + z, foot + x - z, foot + x - z + up, foot + x + z + up, dark);
                props.quad(foot - x - z, foot - x + z, foot - x + z + up, foot - x - z + up, dark);
                const vec3 head = foot + vec3(0.0f, top + 0.55f, 0.0f);
                const float r = 0.2f;
                // Tête : octaèdre (lumière), chapeau pyramidal sombre.
                const std::array<vec3, 6> o{{{r, 0, 0}, {-r, 0, 0}, {0, r * 1.3f, 0}, {0, -r * 1.3f, 0}, {0, 0, r}, {0, 0, -r}}};
                for (const int t : {2, 3})
                {
                    const std::array<int, 4> ring{0, 4, 1, 5};
                    for (std::size_t k = 0; k < 4; ++k)
                    {
                        glow.triOutward(head + o[static_cast<std::size_t>(t)], head + o[static_cast<std::size_t>(ring[k])],
                                        head + o[static_cast<std::size_t>(ring[(k + 1) % 4])], head, kCream * 0.7f);
                    }
                }
                const vec3 capBase = head + vec3(0.0f, r * 1.1f, 0.0f);
                const vec3 apex = capBase + vec3(0.0f, 0.32f, 0.0f);
                const float c = 0.3f;
                const std::array<vec3, 4> cap{{capBase + vec3(-c, 0, -c), capBase + vec3(c, 0, -c), capBase + vec3(c, 0, c), capBase + vec3(-c, 0, c)}};
                for (std::size_t k = 0; k < 4; ++k)
                {
                    props.triOutward(cap[k], cap[(k + 1) % 4], apex, capBase + vec3(0.0f, 0.1f, 0.0f), dark);
                    props.triOutward(cap[k], cap[(k + 1) % 4], capBase, apex, dark);
                }
                g.lanterns.push_back(head);
            }
            carry = 4.0f;
        }
    }

    // Premier plan : gros rocher et arbre de la colline de la caméra, rochers semés sur les berges et les pentes.
    addBlob(props, {-17.0f, heightAt(noise, -17.0f, 60.0f) + 0.5f, 60.0f}, {3.0f, 1.9f, 2.4f}, 0.22f, kRock, 0.1f, rng);
    addBlob(props, {-13.5f, heightAt(noise, -13.5f, 62.0f) + 0.1f, 62.0f}, {1.3f, 0.85f, 1.1f}, 0.25f, kRock * 1.05f, 0.1f, rng);
    addTree(props, {-24.0f, heightAt(noise, -24.0f, 55.0f), 55.0f}, 1.7f, TreeKind::kRound, kClay, rng);
    addTree(props, {-29.0f, heightAt(noise, -29.0f, 52.0f), 52.0f}, 1.5f, TreeKind::kPine, kPine, rng);
    addTree(props, {-20.5f, heightAt(noise, -20.5f, 50.0f), 50.0f}, 1.2f, TreeKind::kRound, kOchre, rng);
    for (int k = 0; k < 70; ++k)
    {
        const float x = rng.range(-120.0f, 120.0f);
        const float z = rng.range(-150.0f, 40.0f);
        const float h = heightAt(noise, x, z);
        const float dx = std::abs(x - riverX(z));
        if (h < 0.2f || pathDistance(x, z) < 3.0f || glm::length(vec2(x, z) - village) < 16.0f || fieldKind(noise, x, z) >= 0)
        {
            continue;
        }
        const float size = dx < 12.0f ? rng.range(0.5f, 1.1f) : rng.range(0.8f, 2.2f);
        addBlob(props, {x, h + size * 0.15f, z}, vec3(1.3f, 0.75f, 1.1f) * size, 0.25f, kRock * rng.range(0.85f, 1.1f), 0.1f, rng);
    }

    // Arbres : grille de 6 m tirée au hasard, forêts sur les pentes, quelques arbres au bord de l'eau ; couleurs d'automne.
    for (int j = 0; j < 40; ++j)
    {
        for (int i = 0; i < 48; ++i)
        {
            const float x = -144.0f + static_cast<float>(i) * 6.0f + rng.range(0.0f, 6.0f);
            const float z = -175.0f + static_cast<float>(j) * 6.0f + rng.range(0.0f, 6.0f);
            const float pick = rng.nextFloat();
            const float scale = rng.range(0.8f, 1.35f);
            const float kindPick = rng.nextFloat();
            const float colorPick = rng.nextFloat();
            const float h = heightAt(noise, x, z);
            const float dx = std::abs(x - riverX(z));
            const vec2 toCamera = vec2(x, z) - vec2(kCameraPosition.x, kCameraPosition.z);
            if (z > 42.0f || h < 0.7f || glm::length(toCamera) < 22.0f || pathDistance(x, z) < 3.2f ||
                glm::length(vec2(x, z) - village) < 17.0f || fieldKind(noise, x, z) >= 0)
            {
                continue;
            }
            const float hx = heightAt(noise, x + 1.0f, z) - h;
            const float hz = heightAt(noise, x, z + 1.0f) - h;
            if (hx * hx + hz * hz > 0.8f)
            {
                continue; // trop raide : la roche reste nue
            }
            const float forest = smoothRamp(16.0f, 40.0f, dx) * 0.7f * smoothRamp(0.35f, 0.6f, noise.fbm(x / 30.0f, z / 30.0f, 83u, 2));
            const float bank = (dx > 7.0f && dx < 12.0f) ? 0.35f : 0.0f;
            if (pick > std::max(forest, bank) + 0.04f)
            {
                continue;
            }
            const TreeKind kind = kindPick < 0.25f + 0.5f * smoothRamp(10.0f, 30.0f, h) ? TreeKind::kPine : TreeKind::kRound;
            vec3 foliage;
            if (kind == TreeKind::kPine)
            {
                foliage = kPine * (0.9f + 0.3f * colorPick);
            }
            else if (colorPick < 0.32f)
            {
                foliage = kMoss;
            }
            else if (colorPick < 0.55f)
            {
                foliage = kOchre;
            }
            else if (colorPick < 0.75f)
            {
                foliage = kClay;
            }
            else if (colorPick < 0.88f)
            {
                foliage = kMossLight;
            }
            else
            {
                foliage = kOchreDark;
            }
            addTree(props, {x, h, z}, scale, kind, foliage, rng);
            ++g.trees;
        }
    }

    addSky(g.backdrop, light);
    addRidges(g.backdrop, noise, light);
    return g;
}

std::uint64_t valleyFingerprint(const ValleyGeometry &geometry)
{
    // Zéros sans signe : -0 et +0 sont la même valeur, mais la négation d'un vecteur n'a pas le même signe de zéro selon la
    // version de glm (paquet Debian 0.9.9.8 : -v.x ; glm de vcpkg, Windows et macOS : 0 - v.x). La vallée est la même ; son
    // empreinte ne doit pas en dépendre.
    struct Hasher
    {
        orosmo::core::Fnv1a fnv;
        void u64(std::uint64_t v) { fnv.u64(v); }
        void f32(float v) { fnv.f32(v == 0.0f ? 0.0f : v); }
        std::uint64_t value() const { return fnv.value(); }
    } h;
    for (const rd::MeshBuilder *b : {&geometry.ground, &geometry.props, &geometry.water, &geometry.glow, &geometry.backdrop})
    {
        h.u64(b->vertexCount());
        for (const rd::MeshVertex &v : b->vertices())
        {
            for (int k = 0; k < 3; ++k)
            {
                h.f32(v.position[k]);
                h.f32(v.normal[k]);
            }
            for (int k = 0; k < 4; ++k)
            {
                h.f32(v.color[k]);
            }
        }
        h.u64(b->indexCount());
        for (const std::uint32_t i : b->indices())
        {
            h.u64(i);
        }
    }
    for (const vec3 &p : geometry.lanterns)
    {
        h.f32(p.x);
        h.f32(p.y);
        h.f32(p.z);
    }
    return h.value();
}

} // namespace demo
