#include "orosmo/renderer/probe_volume.hpp"

#include <glm/gtc/packing.hpp>

#include <bit>
#include <cmath>
#include <cstring>
#include <fstream>
#include <numbers>
#include <string>

namespace orosmo::renderer
{

using core::ErrorCode;
using core::makeError;

namespace
{

bool finite(const glm::vec3 &v) noexcept { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

float signNotZero(float v) noexcept { return v >= 0.0f ? 1.0f : -1.0f; }

// ── Lecture et écriture binaires petit-boutistes ────────────────────────────────────────────────────────────────
class Writer
{
  public:
    void u32(std::uint32_t v)
    {
        for (int i = 0; i < 4; ++i)
        {
            bytes_.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFFu));
        }
    }
    void f32(float v) { u32(std::bit_cast<std::uint32_t>(v)); }
    void u16(std::uint16_t v)
    {
        bytes_.push_back(static_cast<std::byte>(v & 0xFFu));
        bytes_.push_back(static_cast<std::byte>(v >> 8));
    }
    void vec3(const glm::vec3 &v)
    {
        f32(v.x);
        f32(v.y);
        f32(v.z);
    }
    void tag(const char (&t)[5])
    {
        for (int i = 0; i < 4; ++i)
        {
            bytes_.push_back(static_cast<std::byte>(t[i]));
        }
    }
    std::vector<std::byte> take() { return std::move(bytes_); }

  private:
    std::vector<std::byte> bytes_;
};

class Reader
{
  public:
    explicit Reader(std::span<const std::byte> bytes) : bytes_(bytes) {}
    bool u32(std::uint32_t &v)
    {
        if (bytes_.size() - pos_ < 4)
        {
            return false;
        }
        v = 0;
        for (int i = 0; i < 4; ++i)
        {
            v |= static_cast<std::uint32_t>(bytes_[pos_ + static_cast<std::size_t>(i)]) << (8 * i);
        }
        pos_ += 4;
        return true;
    }
    bool f32(float &v)
    {
        std::uint32_t bits = 0;
        if (!u32(bits))
        {
            return false;
        }
        v = std::bit_cast<float>(bits);
        return true;
    }
    bool u16(std::uint16_t &v)
    {
        if (bytes_.size() - pos_ < 2)
        {
            return false;
        }
        v = static_cast<std::uint16_t>(static_cast<std::uint16_t>(bytes_[pos_]) | (static_cast<std::uint16_t>(bytes_[pos_ + 1]) << 8));
        pos_ += 2;
        return true;
    }
    bool vec3(glm::vec3 &v) { return f32(v.x) && f32(v.y) && f32(v.z); }
    bool tag(const char (&t)[5])
    {
        if (bytes_.size() - pos_ < 4)
        {
            return false;
        }
        for (int i = 0; i < 4; ++i)
        {
            if (bytes_[pos_ + static_cast<std::size_t>(i)] != static_cast<std::byte>(t[i]))
            {
                return false;
            }
        }
        pos_ += 4;
        return true;
    }
    std::size_t remaining() const noexcept { return bytes_.size() - pos_; }

  private:
    std::span<const std::byte> bytes_;
    std::size_t pos_ = 0;
};

constexpr std::uint32_t kFormatVersion = 1;

core::Result<> writeFile(const std::filesystem::path &path, const std::vector<std::byte> &bytes)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
    {
        return makeError(ErrorCode::kIo, "cannot write " + path.string());
    }
    out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!out)
    {
        return makeError(ErrorCode::kIo, "cannot write " + path.string());
    }
    return {};
}

core::Result<std::vector<std::byte>> readFile(const std::filesystem::path &path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
    {
        return makeError(ErrorCode::kNotFound, "cannot read " + path.string());
    }
    std::vector<char> raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<std::byte> bytes(raw.size());
    if (!raw.empty())
    {
        std::memcpy(bytes.data(), raw.data(), raw.size());
    }
    return bytes;
}

} // namespace

// ── Directions ─────────────────────────────────────────────────────────────────────────────────────────────────────

glm::vec2 giOctEncode(const glm::vec3 &direction) noexcept
{
    const glm::vec3 n = direction / (std::abs(direction.x) + std::abs(direction.y) + std::abs(direction.z));
    glm::vec2 e(n.x, n.y);
    if (n.z < 0.0f)
    {
        e = (glm::vec2(1.0f) - glm::abs(glm::vec2(e.y, e.x))) * glm::vec2(signNotZero(e.x), signNotZero(e.y));
    }
    return e * 0.5f + 0.5f;
}

glm::vec3 giOctDecode(const glm::vec2 &uv) noexcept
{
    const glm::vec2 f = uv * 2.0f - 1.0f;
    glm::vec3 n(f.x, f.y, 1.0f - std::abs(f.x) - std::abs(f.y));
    const float t = std::clamp(-n.z, 0.0f, 1.0f);
    n.x += n.x >= 0.0f ? -t : t;
    n.y += n.y >= 0.0f ? -t : t;
    return glm::normalize(n);
}

glm::vec3 captureFaceForward(std::uint32_t face) noexcept
{
    static constexpr glm::vec3 kForward[kCaptureFaces] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    return kForward[face % kCaptureFaces];
}

glm::vec3 captureFaceUp(std::uint32_t face) noexcept
{
    static constexpr glm::vec3 kUp[kCaptureFaces] = {{0, 1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}, {0, 1, 0}, {0, 1, 0}};
    return kUp[face % kCaptureFaces];
}

glm::vec3 captureTexelDirection(std::uint32_t face, std::uint32_t x, std::uint32_t y, std::uint32_t size) noexcept
{
    const float s = static_cast<float>(size);
    const float ndcX = 2.0f * (static_cast<float>(x) + 0.5f) / s - 1.0f;
    const float ndcY = 1.0f - 2.0f * (static_cast<float>(y) + 0.5f) / s; // ligne 0 en haut, NDC y = +1 en haut (A26)
    const glm::vec3 forward = captureFaceForward(face);
    const glm::vec3 up = captureFaceUp(face);
    const glm::vec3 right = glm::cross(forward, up);
    return glm::normalize(forward + right * ndcX + up * ndcY);
}

float captureTexelSolidAngle(std::uint32_t x, std::uint32_t y, std::uint32_t size) noexcept
{
    const float s = static_cast<float>(size);
    const float u = 2.0f * (static_cast<float>(x) + 0.5f) / s - 1.0f;
    const float v = 2.0f * (static_cast<float>(y) + 0.5f) / s - 1.0f;
    const float area = 4.0f / (s * s);
    const float r2 = 1.0f + u * u + v * v;
    return area / (r2 * std::sqrt(r2));
}

glm::mat4 captureFaceView(std::uint32_t face, const glm::vec3 &position) noexcept
{
    const glm::vec3 f = captureFaceForward(face);
    const glm::vec3 u = captureFaceUp(face);
    const glm::vec3 s = glm::cross(f, u);
    glm::mat4 view(1.0f);
    view[0][0] = s.x;
    view[1][0] = s.y;
    view[2][0] = s.z;
    view[0][1] = u.x;
    view[1][1] = u.y;
    view[2][1] = u.z;
    view[0][2] = -f.x;
    view[1][2] = -f.y;
    view[2][2] = -f.z;
    view[3][0] = -glm::dot(s, position);
    view[3][1] = -glm::dot(u, position);
    view[3][2] = glm::dot(f, position);
    return view;
}

glm::mat4 captureProjection(float nearPlane) noexcept
{
    // Reverse-Z, plan lointain infini : clip = (x, y, near, -z) ; profondeur 1 au plan proche, 0 à l'infini.
    glm::mat4 p(0.0f);
    p[0][0] = 1.0f;
    p[1][1] = 1.0f;
    p[2][3] = -1.0f;
    p[3][2] = nearPlane;
    return p;
}

std::uint32_t captureFaceMask(const Aabb &box, const glm::vec3 &position, std::uint32_t size, float nearPlane) noexcept
{
    // Marges : arrondi des positions calculées par le GPU (une trentaine d'unités du dernier chiffre), et accroche des sommets à la grille
    // sous-pixel du rastériseur (1/256 de texel).
    constexpr float kTexelSlack = 1.0f / 32.0f;
    const glm::vec3 reach = glm::max(glm::abs(box.min), glm::abs(box.max)) + glm::abs(position);
    const glm::vec3 slack(4e-6f * std::max({reach.x, reach.y, reach.z}));
    const glm::vec3 lo = box.min - position - slack;
    const glm::vec3 hi = box.max - position + slack;
    const float half = 0.5f * static_cast<float>(size);
    // Tranche [a, b] d'un axe de l'image, vue entre les profondeurs `from` et `to` : contient-elle le centre d'un texel ?
    const auto coversCenter = [&](float a, float b, float from, float to)
    {
        // Centres en k + 0,5 : le dernier avant la fin de la tranche doit être après son début.
        const float low = (a >= 0.0f ? a / to : a / from) * half + half - kTexelSlack - 0.5f;
        const float high = std::min((b >= 0.0f ? b / from : b / to) * half + half + kTexelSlack, static_cast<float>(size)) - 0.5f;
        return high >= 0.0f && static_cast<float>(static_cast<int>(high)) >= low;
    };
    // Cas courant, un objet petit devant sa distance : toute la boîte est dans la pyramide de la face vers laquelle est son centre.
    {
        const glm::vec3 center = lo + hi;
        const glm::vec3 size3 = glm::abs(center);
        const int axis = size3.x >= size3.y ? (size3.x >= size3.z ? 0 : 2) : (size3.y >= size3.z ? 1 : 2);
        const bool negative = center[axis] < 0.0f;
        const int u = (axis + 1) % 3;
        const int v = (axis + 2) % 3;
        const float from = negative ? -hi[axis] : lo[axis];
        if (from >= nearPlane && std::max(-lo[u], hi[u]) <= from && std::max(-lo[v], hi[v]) <= from)
        {
            const float to = negative ? -lo[axis] : hi[axis];
            return coversCenter(lo[u], hi[u], from, to) && coversCenter(lo[v], hi[v], from, to)
                       ? 1u << (2u * static_cast<std::uint32_t>(axis) + (negative ? 1u : 0u))
                       : 0u;
        }
    }
    std::uint32_t mask = 0;
    for (int axis = 0; axis < 3; ++axis)
    {
        const int u = (axis + 1) % 3;
        const int v = (axis + 2) % 3;
        for (std::uint32_t side = 0; side < 2; ++side) // faces +axe puis -axe (captureFaceForward)
        {
            const float to = side == 0 ? hi[axis] : -lo[axis];
            // Derrière la face, ou hors de sa pyramide à 90 degrés ; comptés sans branche : imprévisible.
            const int outside = int{to < nearPlane} + int{lo[u] > to} + int{hi[u] < -to} + int{lo[v] > to} + int{hi[v] < -to};
            if (outside != 0)
            {
                continue;
            }
            const float from = std::max(side == 0 ? lo[axis] : -hi[axis], nearPlane);
            if (coversCenter(lo[u], hi[u], from, to) && coversCenter(lo[v], hi[v], from, to))
            {
                mask |= 1u << (2u * static_cast<std::uint32_t>(axis) + side);
            }
        }
    }
    return mask;
}

// ── Grille ─────────────────────────────────────────────────────────────────────────────────────────────────────────

core::Result<IrradianceVolumeLayout> IrradianceVolumeLayout::create(const IrradianceVolumeDesc &desc)
{
    if (!finite(desc.boxMin) || !finite(desc.boxMax) || !std::isfinite(desc.spacing) || !(desc.spacing > 0.0f))
    {
        return makeError(ErrorCode::kInvalidArgument, "irradiance volume: the box and the spacing must be finite, the spacing > 0");
    }
    const glm::vec3 size = desc.boxMax - desc.boxMin;
    if (!(size.x > 0.0f && size.y > 0.0f && size.z > 0.0f))
    {
        return makeError(ErrorCode::kInvalidArgument,
                         "irradiance volume: the box is empty (boxMax must be greater than boxMin on each axis)");
    }
    IrradianceVolumeLayout layout;
    layout.desc_ = desc;
    std::uint64_t total = 1;
    for (int a = 0; a < 3; ++a)
    {
        // Tolérance relative : 10 m tous les 2,5 m donne 5 sondes, pas 6 à cause d'un arrondi.
        const double cells = std::ceil(static_cast<double>(size[a]) / static_cast<double>(desc.spacing) - 1e-4);
        const double count = std::max(cells, 1.0) + 1.0;
        if (count > static_cast<double>(kMaxIrradianceProbes))
        {
            return makeError(ErrorCode::kOutOfRange, "irradiance volume: more than " + std::to_string(kMaxIrradianceProbes) + " probes");
        }
        layout.counts_[a] = static_cast<std::uint32_t>(count);
        layout.cell_[a] = size[a] / static_cast<float>(layout.counts_[a] - 1);
        total *= layout.counts_[a];
    }
    if (total > kMaxIrradianceProbes)
    {
        return makeError(ErrorCode::kOutOfRange, "irradiance volume: " + std::to_string(total) + " probes, at most " +
                                                     std::to_string(kMaxIrradianceProbes) + " (increase the spacing)");
    }
    return layout;
}

glm::uvec3 IrradianceVolumeLayout::probeCoords(std::uint32_t index) const noexcept
{
    const std::uint32_t x = index % counts_.x;
    const std::uint32_t y = (index / counts_.x) % counts_.y;
    const std::uint32_t z = index / (counts_.x * counts_.y);
    return {x, y, z};
}

glm::vec3 IrradianceVolumeLayout::probePosition(std::uint32_t index) const noexcept
{
    return desc_.boxMin + glm::vec3(probeCoords(index)) * cell_;
}

bool IrradianceVolumeLayout::contains(const glm::vec3 &position) const noexcept
{
    return glm::all(glm::greaterThanEqual(position, desc_.boxMin)) && glm::all(glm::lessThanEqual(position, desc_.boxMax));
}

float IrradianceVolumeLayout::blendWeight(const glm::vec3 &position) const noexcept
{
    if (probeCount() == 0)
    {
        return 0.0f;
    }
    const glm::vec3 outside = glm::max(desc_.boxMin - position, glm::vec3(0.0f)) + glm::max(position - desc_.boxMax, glm::vec3(0.0f));
    return std::clamp(1.0f - glm::length(outside) / (0.5f * minCellSize()), 0.0f, 1.0f);
}

glm::uvec2 IrradianceVolumeLayout::visibilityAtlasSize() const noexcept
{
    const std::uint32_t count = probeCount();
    const std::uint32_t columns = std::min(count, kGiVisibilityTilesPerRow);
    const std::uint32_t rows = (count + kGiVisibilityTilesPerRow - 1) / kGiVisibilityTilesPerRow;
    return {std::max(columns, 1u) * kGiVisibilityTile, std::max(rows, 1u) * kGiVisibilityTile};
}

glm::uvec2 IrradianceVolumeLayout::visibilityTileOrigin(std::uint32_t index) const noexcept
{
    return {(index % kGiVisibilityTilesPerRow) * kGiVisibilityTile, (index / kGiVisibilityTilesPerRow) * kGiVisibilityTile};
}

IrradianceVolumeData IrradianceVolumeData::empty(const IrradianceVolumeLayout &layout)
{
    IrradianceVolumeData data;
    data.layout = layout;
    const std::size_t count = layout.probeCount();
    data.irradiance.assign(count, ShIrradiance{});
    data.state.assign(count, kProbeEmpty);
    const float d = layout.maxVisibilityDistance();
    data.visibility.assign(count * kGiVisibilityTexels * kGiVisibilityTexels, glm::vec2(d, d * d));
    return data;
}

bool IrradianceVolumeData::consistent() const noexcept
{
    const std::size_t count = layout.probeCount();
    return count > 0 && irradiance.size() == count && state.size() == count &&
           visibility.size() == count * kGiVisibilityTexels * kGiVisibilityTexels;
}

float chebyshevVisibility(const glm::vec2 &moments, float distance) noexcept
{
    const float mean = moments.x;
    if (distance <= mean)
    {
        return 1.0f;
    }
    const float variance = std::abs(moments.y - mean * mean);
    const float d = distance - mean;
    const float p = variance / (variance + d * d);
    return std::max(p * p * p, 0.0f);
}

glm::uvec2 visibilityBorderSource(const glm::uvec2 &t) noexcept
{
    constexpr std::uint32_t last = kGiVisibilityTile - 1;    // 9
    constexpr std::uint32_t inner = kGiVisibilityTexels - 1; // 7
    const bool left = t.x == 0;
    const bool right = t.x == last;
    const bool top = t.y == 0;
    const bool bottom = t.y == last;
    if ((left || right) && (top || bottom))
    {
        return {left ? inner : 0u, top ? inner : 0u}; // coin : le coin opposé
    }
    if (top || bottom)
    {
        return {kGiVisibilityTexels - t.x, top ? 0u : inner}; // ligne : miroir horizontal
    }
    if (left || right)
    {
        return {left ? 0u : inner, kGiVisibilityTexels - t.y}; // colonne : miroir vertical
    }
    return {t.x - 1, t.y - 1};
}

glm::vec2 sampleVisibility(const IrradianceVolumeData &data, std::uint32_t probe, const glm::vec3 &direction) noexcept
{
    // Même lecture que le GPU : filtrage bilinéaire dans la tuile (bordure comprise), centres des texels à k + 0,5.
    const glm::vec2 uv = giOctEncode(direction);
    const glm::vec2 t = uv * static_cast<float>(kGiVisibilityTexels) + 1.0f - 0.5f;
    const glm::vec2 base = glm::floor(t);
    const glm::vec2 f = t - base;
    glm::vec2 result(0.0f);
    for (int dy = 0; dy < 2; ++dy)
    {
        for (int dx = 0; dx < 2; ++dx)
        {
            const glm::ivec2 k =
                glm::clamp(glm::ivec2(base) + glm::ivec2(dx, dy), glm::ivec2(0), glm::ivec2(static_cast<int>(kGiVisibilityTile) - 1));
            const glm::uvec2 src = visibilityBorderSource(glm::uvec2(k));
            const float w = (dx == 0 ? 1.0f - f.x : f.x) * (dy == 0 ? 1.0f - f.y : f.y);
            result += w * data.moments(probe, src.x, src.y);
        }
    }
    return result;
}

VolumeSample sampleIrradianceVolume(const IrradianceVolumeData &data, const glm::vec3 &position, const glm::vec3 &normal,
                                    const glm::vec3 &toEye, float normalBias, float viewBias) noexcept
{
    VolumeSample out;
    if (!data.consistent())
    {
        return out;
    }
    const IrradianceVolumeLayout &layout = data.layout;
    const float volumeWeight = layout.blendWeight(position);
    if (volumeWeight <= 0.0f)
    {
        return out;
    }
    const glm::vec3 biased = position + normal * normalBias + toEye * viewBias;
    const glm::vec3 cell = layout.cellSize();
    const glm::vec3 local = (biased - layout.desc().boxMin) / cell;
    const glm::ivec3 maxBase = glm::ivec3(layout.counts()) - 2;
    const glm::ivec3 base = glm::clamp(glm::ivec3(glm::floor(local)), glm::ivec3(0), maxBase);
    const glm::vec3 alpha = glm::clamp(local - glm::vec3(base), glm::vec3(0.0f), glm::vec3(1.0f));
    glm::vec3 sum(0.0f);
    float total = 0.0f;
    for (int corner = 0; corner < 8; ++corner)
    {
        const glm::ivec3 offset(corner & 1, (corner >> 1) & 1, (corner >> 2) & 1);
        const std::uint32_t index = layout.probeIndex(glm::uvec3(base + offset));
        if (data.state[index] != kProbeValid)
        {
            continue;
        }
        const glm::vec3 probePos = layout.probePosition(index);
        const glm::vec3 trilinear = glm::mix(glm::vec3(1.0f) - alpha, alpha, glm::vec3(offset));
        float weight = 1.0f;
        // Sonde derrière la surface : poids réduit, jamais nul (une grille lâche n'a parfois que celles-là).
        // Point confondu avec la sonde : normalize du vecteur nul donnerait NaN ; repli sur la normale (sonde « devant »).
        const glm::vec3 offsetToProbe = probePos - position;
        const glm::vec3 toProbe = glm::dot(offsetToProbe, offsetToProbe) > 1e-12f ? glm::normalize(offsetToProbe) : normal;
        const float wrap = (glm::dot(toProbe, normal) + 1.0f) * 0.5f;
        weight *= wrap * wrap + 0.2f;
        // Visibilité : la sonde voit-elle le point (décalé) ?
        const glm::vec3 probeToPoint = biased - probePos;
        const float distance = glm::length(probeToPoint);
        const glm::vec3 dir = distance > 1e-6f ? probeToPoint / distance : glm::vec3(0.0f, 1.0f, 0.0f);
        weight *= std::max(0.05f, chebyshevVisibility(sampleVisibility(data, index, dir), distance));
        weight = std::max(weight, 1e-6f);
        // Écrase les petits poids (DDGI) : une sonde à peine visible ne laisse pas passer de lumière.
        constexpr float kCrush = 0.2f;
        if (weight < kCrush)
        {
            weight *= weight * weight / (kCrush * kCrush);
        }
        weight *= trilinear.x * trilinear.y * trilinear.z;
        sum += weight * data.irradiance[index].evaluate(normal);
        total += weight;
    }
    if (total <= 0.0f)
    {
        return out;
    }
    out.irradiance = sum / total;
    out.weight = volumeWeight;
    return out;
}

// ── M10 bis L12 : plusieurs grilles ─────────────────────────────────────────────────────────────────────────────────

std::vector<std::uint32_t> giGridPriority(std::span<const float> minCellSizes)
{
    std::vector<std::uint32_t> order(minCellSizes.size());
    for (std::uint32_t i = 0; i < order.size(); ++i)
    {
        order[i] = i;
    }
    std::ranges::stable_sort(order, [&](std::uint32_t a, std::uint32_t b) { return minCellSizes[a] < minCellSizes[b]; });
    return order;
}

void accumulateGridSample(VolumeSample &accumulated, const VolumeSample &next) noexcept
{
    if (next.weight <= 0.0f)
    {
        return;
    }
    if (accumulated.weight <= 0.0f)
    {
        accumulated = next; // première grille : telle quelle (une seule grille = L6, octet pour octet)
        return;
    }
    const float add = next.weight * (1.0f - accumulated.weight);
    const float t = add / (accumulated.weight + add);
    accumulated.irradiance = accumulated.irradiance + (next.irradiance - accumulated.irradiance) * t; // mix() de GLSL
    accumulated.weight += add;
}

VolumeSample sampleIrradianceVolumes(std::span<const IrradianceVolumeData> volumes, const glm::vec3 &position, const glm::vec3 &normal,
                                     const glm::vec3 &toEye, float normalBias, float viewBias)
{
    std::vector<float> cells;
    cells.reserve(volumes.size());
    for (const IrradianceVolumeData &v : volumes)
    {
        cells.push_back(v.layout.minCellSize());
    }
    VolumeSample out;
    for (const std::uint32_t i : giGridPriority(cells))
    {
        if (out.weight >= 1.0f)
        {
            break;
        }
        const float cell = cells[i];
        accumulateGridSample(out, sampleIrradianceVolume(volumes[i], position, normal, toEye, normalBias * cell, viewBias * cell));
    }
    return out;
}

glm::uvec2 giVisibilityAtlasSize(std::uint32_t probeCount) noexcept
{
    const std::uint32_t columns = std::min(probeCount, kGiVisibilityTilesPerRow);
    // Quotient et reste : (probeCount + 63) / 64 déborderait près de UINT32_MAX.
    const std::uint32_t rows = probeCount / kGiVisibilityTilesPerRow + (probeCount % kGiVisibilityTilesPerRow != 0 ? 1u : 0u);
    return {std::max(columns, 1u) * kGiVisibilityTile, std::max(rows, 1u) * kGiVisibilityTile};
}

ProbeProjection projectProbeCapture(const ProbeCapture &capture, const SkyRadiance &sky, float maxDistance, float sharpness)
{
    ProbeProjection result;
    const std::uint32_t size = capture.size;
    if (size == 0)
    {
        return result;
    }
    std::array<glm::dvec3, 9> sums{};
    double totalSolid = 0.0;
    double backface = 0.0;
    std::array<double, kGiVisibilityTexels * kGiVisibilityTexels> wSum{};
    std::array<glm::dvec2, kGiVisibilityTexels * kGiVisibilityTexels> mSum{};
    std::array<glm::vec3, kGiVisibilityTexels * kGiVisibilityTexels> texelDirections{};
    for (std::uint32_t j = 0; j < kGiVisibilityTexels; ++j)
    {
        for (std::uint32_t i = 0; i < kGiVisibilityTexels; ++i)
        {
            texelDirections[j * kGiVisibilityTexels + i] =
                giOctDecode((glm::vec2(static_cast<float>(i), static_cast<float>(j)) + 0.5f) / static_cast<float>(kGiVisibilityTexels));
        }
    }
    for (std::uint32_t face = 0; face < kCaptureFaces; ++face)
    {
        const std::vector<glm::vec4> &texels = capture.faces[face];
        for (std::uint32_t y = 0; y < size; ++y)
        {
            for (std::uint32_t x = 0; x < size; ++x)
            {
                const glm::vec4 texel = texels[std::size_t{y} * size + x];
                const glm::vec3 d = captureTexelDirection(face, x, y, size);
                const float dw = captureTexelSolidAngle(x, y, size);
                glm::vec3 radiance(0.0f);
                float distance = maxDistance;
                if (texel.a == 0.0f)
                {
                    radiance = sky ? sky(d) : glm::vec3(0.0f);
                }
                else if (texel.a < 0.0f)
                {
                    backface += dw;
                    distance = std::min(-texel.a, maxDistance);
                }
                else
                {
                    radiance = glm::vec3(texel);
                    distance = std::min(texel.a, maxDistance);
                }
                const std::array<float, 9> y9 = shBasis(d);
                for (std::size_t k = 0; k < 9; ++k)
                {
                    sums[k] += glm::dvec3(radiance) * static_cast<double>(y9[k] * dw);
                }
                totalSolid += dw;
                for (std::size_t t = 0; t < texelDirections.size(); ++t)
                {
                    const float c = std::max(glm::dot(texelDirections[t], d), 0.0f);
                    if (c <= 0.0f)
                    {
                        continue;
                    }
                    const double w = static_cast<double>(std::pow(c, sharpness) * dw);
                    wSum[t] += w;
                    mSum[t] += w * glm::dvec2(distance, static_cast<double>(distance) * distance);
                }
            }
        }
    }
    // Normalisée à 4π (les angles solides discrets s'en écartent un peu), puis convolution par le cosinus / π (1, 2/3, 1/4).
    static constexpr double kBand[9] = {1.0, 2.0 / 3.0, 2.0 / 3.0, 2.0 / 3.0, 0.25, 0.25, 0.25, 0.25, 0.25};
    const double norm = totalSolid > 0.0 ? 4.0 * std::numbers::pi / totalSolid : 0.0;
    for (std::size_t k = 0; k < 9; ++k)
    {
        result.irradiance.coefficients[k] = glm::vec3(sums[k] * (norm * kBand[k]));
    }
    for (std::size_t t = 0; t < texelDirections.size(); ++t)
    {
        result.visibility[t] = wSum[t] > 0.0 ? glm::vec2(mSum[t] / wSum[t]) : glm::vec2(maxDistance, maxDistance * maxDistance);
    }
    result.backfaceFraction = totalSolid > 0.0 ? static_cast<float>(backface / totalSolid) : 0.0f;
    return result;
}

void blendProbe(IrradianceVolumeData &data, std::uint32_t probe, const ProbeProjection &projection, float hysteresis) noexcept
{
    if (!data.consistent() || probe >= data.layout.probeCount())
    {
        return;
    }
    const float h = data.state[probe] == kProbeEmpty ? 0.0f : std::clamp(hysteresis, 0.0f, 1.0f);
    for (std::size_t k = 0; k < 9; ++k)
    {
        data.irradiance[probe].coefficients[k] = glm::mix(projection.irradiance.coefficients[k], data.irradiance[probe].coefficients[k], h);
    }
    const std::size_t base = std::size_t{probe} * kGiVisibilityTexels * kGiVisibilityTexels;
    for (std::size_t t = 0; t < projection.visibility.size(); ++t)
    {
        data.visibility[base + t] = glm::mix(projection.visibility[t], data.visibility[base + t], h);
    }
    data.state[probe] = projection.backfaceFraction > 0.25f ? kProbeInside : kProbeValid;
}

std::vector<std::uint16_t> visibilityAtlasTexels(const IrradianceVolumeData &data)
{
    const glm::uvec2 size = data.layout.visibilityAtlasSize();
    std::vector<std::uint16_t> texels(std::size_t{size.x} * size.y * 4, glm::packHalf1x16(0.0f));
    if (!data.consistent())
    {
        return texels;
    }
    for (std::uint32_t probe = 0; probe < data.layout.probeCount(); ++probe)
    {
        const glm::uvec2 origin = data.layout.visibilityTileOrigin(probe);
        for (std::uint32_t y = 0; y < kGiVisibilityTile; ++y)
        {
            for (std::uint32_t x = 0; x < kGiVisibilityTile; ++x)
            {
                const glm::uvec2 src = visibilityBorderSource({x, y});
                const glm::vec2 m = data.moments(probe, src.x, src.y);
                const std::size_t at = (std::size_t{origin.y + y} * size.x + origin.x + x) * 4;
                texels[at + 0] = glm::packHalf1x16(m.x);
                texels[at + 1] = glm::packHalf1x16(m.y);
                texels[at + 2] = glm::packHalf1x16(0.0f);
                texels[at + 3] = glm::packHalf1x16(1.0f);
            }
        }
    }
    return texels;
}

core::Result<std::vector<glm::vec2>> visibilityFromAtlas(const IrradianceVolumeLayout &layout, std::span<const std::uint16_t> texels)
{
    const glm::uvec2 size = layout.visibilityAtlasSize();
    if (texels.size() != std::size_t{size.x} * size.y * 4)
    {
        return makeError(ErrorCode::kInvalidArgument, "visibilityFromAtlas: the atlas does not match the volume");
    }
    std::vector<glm::vec2> moments(std::size_t{layout.probeCount()} * kGiVisibilityTexels * kGiVisibilityTexels);
    for (std::uint32_t probe = 0; probe < layout.probeCount(); ++probe)
    {
        const glm::uvec2 origin = layout.visibilityTileOrigin(probe);
        for (std::uint32_t j = 0; j < kGiVisibilityTexels; ++j)
        {
            for (std::uint32_t i = 0; i < kGiVisibilityTexels; ++i)
            {
                const std::size_t at = (std::size_t{origin.y + 1 + j} * size.x + origin.x + 1 + i) * 4;
                moments[(std::size_t{probe} * kGiVisibilityTexels + j) * kGiVisibilityTexels + i] =
                    glm::vec2(glm::unpackHalf1x16(texels[at]), glm::unpackHalf1x16(texels[at + 1]));
            }
        }
    }
    return moments;
}

std::vector<std::byte> encodeIrradianceVolume(const IrradianceVolumeData &data)
{
    Writer w;
    w.tag("OGIV");
    w.u32(kFormatVersion);
    w.vec3(data.layout.desc().boxMin);
    w.vec3(data.layout.desc().boxMax);
    w.f32(data.layout.desc().spacing);
    w.u32(data.layout.probeCount());
    w.u32(kGiVisibilityTexels);
    if (data.consistent())
    {
        for (std::uint32_t p = 0; p < data.layout.probeCount(); ++p)
        {
            w.f32(data.state[p]);
            for (const glm::vec3 &c : data.irradiance[p].coefficients)
            {
                w.vec3(c);
            }
            for (std::uint32_t t = 0; t < kGiVisibilityTexels * kGiVisibilityTexels; ++t)
            {
                const glm::vec2 m = data.visibility[std::size_t{p} * kGiVisibilityTexels * kGiVisibilityTexels + t];
                w.f32(m.x);
                w.f32(m.y);
            }
        }
    }
    return w.take();
}

core::Result<IrradianceVolumeData> decodeIrradianceVolume(std::span<const std::byte> bytes)
{
    Reader r(bytes);
    std::uint32_t version = 0;
    if (!r.tag("OGIV") || !r.u32(version))
    {
        return makeError(ErrorCode::kParse, "irradiance volume: not an OGIV file");
    }
    if (version != kFormatVersion)
    {
        return makeError(ErrorCode::kVersionMismatch,
                         "irradiance volume: version " + std::to_string(version) + ", expected " + std::to_string(kFormatVersion));
    }
    IrradianceVolumeDesc desc;
    std::uint32_t count = 0;
    std::uint32_t texels = 0;
    if (!r.vec3(desc.boxMin) || !r.vec3(desc.boxMax) || !r.f32(desc.spacing) || !r.u32(count) || !r.u32(texels))
    {
        return makeError(ErrorCode::kParse, "irradiance volume: truncated header");
    }
    auto layout = IrradianceVolumeLayout::create(desc);
    if (!layout)
    {
        return makeError(ErrorCode::kParse, "irradiance volume: " + layout.error().message);
    }
    if (count != layout->probeCount() || texels != kGiVisibilityTexels)
    {
        return makeError(ErrorCode::kParse, "irradiance volume: the probe count or the visibility size does not match the box");
    }
    constexpr std::size_t kPerProbe = 4 * (1 + 27 + 2 * kGiVisibilityTexels * kGiVisibilityTexels);
    if (r.remaining() != std::size_t{count} * kPerProbe)
    {
        return makeError(ErrorCode::kParse, "irradiance volume: " + std::to_string(r.remaining()) + " bytes of probes, expected " +
                                                std::to_string(std::size_t{count} * kPerProbe));
    }
    IrradianceVolumeData data = IrradianceVolumeData::empty(*layout);
    for (std::uint32_t p = 0; p < count; ++p)
    {
        r.f32(data.state[p]);
        for (glm::vec3 &c : data.irradiance[p].coefficients)
        {
            r.vec3(c);
        }
        for (std::uint32_t t = 0; t < kGiVisibilityTexels * kGiVisibilityTexels; ++t)
        {
            glm::vec2 &m = data.visibility[std::size_t{p} * kGiVisibilityTexels * kGiVisibilityTexels + t];
            r.f32(m.x);
            r.f32(m.y);
        }
        if (data.state[p] != kProbeEmpty && data.state[p] != kProbeValid && data.state[p] != kProbeInside)
        {
            return makeError(ErrorCode::kParse, "irradiance volume: probe " + std::to_string(p) + " has an unknown state");
        }
    }
    return data;
}

core::Result<> saveIrradianceVolume(const std::filesystem::path &path, const IrradianceVolumeData &data)
{
    if (!data.consistent())
    {
        return makeError(ErrorCode::kInvalidArgument, "saveIrradianceVolume: the data does not match its layout");
    }
    return writeFile(path, encodeIrradianceVolume(data));
}

core::Result<IrradianceVolumeData> loadIrradianceVolume(const std::filesystem::path &path)
{
    auto bytes = readFile(path);
    if (!bytes)
    {
        return std::unexpected(bytes.error());
    }
    return decodeIrradianceVolume(*bytes);
}

// ── Sondes de reflet ───────────────────────────────────────────────────────────────────────────────────────────────

core::Result<> validateReflectionProbe(const ReflectionProbeDesc &desc)
{
    if (!finite(desc.position) || !finite(desc.boxMin) || !finite(desc.boxMax) || !std::isfinite(desc.blendDistance) ||
        desc.blendDistance < 0.0f)
    {
        return makeError(ErrorCode::kInvalidArgument, "reflection probe: values must be finite and the blend distance >= 0");
    }
    const glm::vec3 size = desc.boxMax - desc.boxMin;
    if (!(size.x > 0.0f && size.y > 0.0f && size.z > 0.0f))
    {
        return makeError(ErrorCode::kInvalidArgument, "reflection probe: the box is empty");
    }
    if (glm::any(glm::lessThan(desc.position, desc.boxMin)) || glm::any(glm::greaterThan(desc.position, desc.boxMax)))
    {
        return makeError(ErrorCode::kInvalidArgument, "reflection probe: the capture point must be inside its box");
    }
    return {};
}

float reflectionProbeWeight(const ReflectionProbeDesc &desc, const glm::vec3 &position) noexcept
{
    const glm::vec3 inside = glm::min(position - desc.boxMin, desc.boxMax - position);
    const float d = std::min(inside.x, std::min(inside.y, inside.z));
    if (d < 0.0f)
    {
        return 0.0f;
    }
    return desc.blendDistance > 0.0f ? std::clamp(d / desc.blendDistance, 0.0f, 1.0f) : 1.0f;
}

glm::vec3 boxProjectedDirection(const ReflectionProbeDesc &desc, const glm::vec3 &position, const glm::vec3 &direction) noexcept
{
    const glm::vec3 safe =
        glm::vec3(std::abs(direction.x) > 1e-6f ? direction.x : 1e-6f, std::abs(direction.y) > 1e-6f ? direction.y : 1e-6f,
                  std::abs(direction.z) > 1e-6f ? direction.z : 1e-6f);
    const glm::vec3 t1 = (desc.boxMax - position) / safe;
    const glm::vec3 t2 = (desc.boxMin - position) / safe;
    const glm::vec3 far = glm::max(t1, t2);
    const float t = std::max(std::min(far.x, std::min(far.y, far.z)), 0.0f);
    const glm::vec3 hit = position + direction * t - desc.position;
    const float len = glm::length(hit);
    return len > 1e-6f ? hit / len : direction;
}

bool ReflectionProbeData::consistent() const noexcept
{
    if (size == 0 || mipLevels == 0 || levels.size() != mipLevels)
    {
        return false;
    }
    for (std::uint32_t i = 0; i < mipLevels; ++i)
    {
        const std::size_t side = std::max(size >> i, 1u);
        if (levels[i].size() != side * side * 4)
        {
            return false;
        }
    }
    return true;
}

std::vector<std::byte> encodeReflectionProbe(const ReflectionProbeData &data)
{
    Writer w;
    w.tag("OGIR");
    w.u32(kFormatVersion);
    w.vec3(data.desc.position);
    w.vec3(data.desc.boxMin);
    w.vec3(data.desc.boxMax);
    w.f32(data.desc.blendDistance);
    w.u32(data.size);
    w.u32(data.mipLevels);
    if (data.consistent())
    {
        for (const std::vector<std::uint16_t> &level : data.levels)
        {
            for (const std::uint16_t h : level)
            {
                w.u16(h);
            }
        }
    }
    return w.take();
}

core::Result<ReflectionProbeData> decodeReflectionProbe(std::span<const std::byte> bytes)
{
    Reader r(bytes);
    std::uint32_t version = 0;
    if (!r.tag("OGIR") || !r.u32(version))
    {
        return makeError(ErrorCode::kParse, "reflection probe: not an OGIR file");
    }
    if (version != kFormatVersion)
    {
        return makeError(ErrorCode::kVersionMismatch,
                         "reflection probe: version " + std::to_string(version) + ", expected " + std::to_string(kFormatVersion));
    }
    ReflectionProbeData data;
    if (!r.vec3(data.desc.position) || !r.vec3(data.desc.boxMin) || !r.vec3(data.desc.boxMax) || !r.f32(data.desc.blendDistance) ||
        !r.u32(data.size) || !r.u32(data.mipLevels))
    {
        return makeError(ErrorCode::kParse, "reflection probe: truncated header");
    }
    if (auto valid = validateReflectionProbe(data.desc); !valid)
    {
        return makeError(ErrorCode::kParse, valid.error().message);
    }
    if (data.size == 0 || data.size > 4096 || data.mipLevels == 0 || data.mipLevels > static_cast<std::uint32_t>(std::bit_width(data.size)))
    {
        return makeError(ErrorCode::kParse, "reflection probe: bad size or level count");
    }
    std::size_t expected = 0;
    for (std::uint32_t i = 0; i < data.mipLevels; ++i)
    {
        const std::size_t side = std::max(data.size >> i, 1u);
        expected += side * side * 4 * 2;
    }
    if (r.remaining() != expected)
    {
        return makeError(ErrorCode::kParse,
                         "reflection probe: " + std::to_string(r.remaining()) + " bytes of texels, expected " + std::to_string(expected));
    }
    data.levels.resize(data.mipLevels);
    for (std::uint32_t i = 0; i < data.mipLevels; ++i)
    {
        const std::size_t side = std::max(data.size >> i, 1u);
        data.levels[i].resize(side * side * 4);
        for (std::uint16_t &h : data.levels[i])
        {
            r.u16(h);
        }
    }
    return data;
}

core::Result<> saveReflectionProbe(const std::filesystem::path &path, const ReflectionProbeData &data)
{
    if (!data.consistent())
    {
        return makeError(ErrorCode::kInvalidArgument, "saveReflectionProbe: the levels do not match the size");
    }
    return writeFile(path, encodeReflectionProbe(data));
}

core::Result<ReflectionProbeData> loadReflectionProbe(const std::filesystem::path &path)
{
    auto bytes = readFile(path);
    if (!bytes)
    {
        return std::unexpected(bytes.error());
    }
    return decodeReflectionProbe(*bytes);
}

} // namespace orosmo::renderer
