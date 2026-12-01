#include <orosmo/audio/occlusion.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <utility>

namespace orosmo::audio
{
namespace
{
constexpr double kSpread = 0.35;    // metres between the middle ray and those around
constexpr double kThinnest = 0.005; // a flat shape (a plane) still has a thickness

bool boxCrossed(const core::DVec3 &from, const core::DVec3 &to, const core::DVec3 &centre, const core::DVec3 &half)
{
    const core::DVec3 direction = to - from;
    double enter = 0.0;
    double leave = 1.0;
    for (int axis = 0; axis < 3; ++axis)
    {
        const double low = centre[axis] - half[axis] - from[axis];
        const double high = centre[axis] + half[axis] - from[axis];
        if (std::abs(direction[axis]) < 1.0e-12)
        {
            if (low > 0.0 || high < 0.0)
                return false;
            continue;
        }
        const double a = low / direction[axis];
        const double b = high / direction[axis];
        enter = std::max(enter, std::min(a, b));
        leave = std::min(leave, std::max(a, b));
    }
    return enter <= leave;
}

bool sphereCrossed(const core::DVec3 &from, const core::DVec3 &to, const core::DVec3 &centre, const core::DVec3 &half)
{
    const core::DVec3 a = (from - centre) / half; // the ellipsoid becomes the unit sphere
    const core::DVec3 d = (to - centre) / half - a;
    const double length = glm::dot(d, d);
    const double t = length > 1.0e-12 ? std::clamp(-glm::dot(a, d) / length, 0.0, 1.0) : 0.0;
    const core::DVec3 nearest = a + d * t;
    return glm::dot(nearest, nearest) <= 1.0;
}

bool meshCrossed(const core::DVec3 &from, const core::DVec3 &to, const AcousticMesh &mesh)
{
    const core::DVec3 direction = to - from;
    for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3)
    {
        if (mesh.indices[i] >= mesh.vertices.size() || mesh.indices[i + 1] >= mesh.vertices.size() ||
            mesh.indices[i + 2] >= mesh.vertices.size())
            continue;
        const core::DVec3 v0(mesh.vertices[mesh.indices[i]]);
        const core::DVec3 e1 = core::DVec3(mesh.vertices[mesh.indices[i + 1]]) - v0;
        const core::DVec3 e2 = core::DVec3(mesh.vertices[mesh.indices[i + 2]]) - v0;
        const core::DVec3 p = glm::cross(direction, e2);
        const double det = glm::dot(e1, p);
        if (std::abs(det) < 1.0e-12)
            continue;
        const core::DVec3 s = from - v0;
        const double u = glm::dot(s, p) / det;
        if (u < 0.0 || u > 1.0)
            continue;
        const core::DVec3 q = glm::cross(s, e1);
        const double v = glm::dot(direction, q) / det;
        if (v < 0.0 || u + v > 1.0)
            continue;
        const double t = glm::dot(e2, q) / det;
        if (t >= 0.0 && t <= 1.0)
            return true;
    }
    return false;
}
} // namespace

bool crosses(const Occluder &occluder, const core::DVec3 &from, const core::DVec3 &to)
{
    // In the space of the object. A scale of zero is thickened rather than inverted : across the two other axes, so that a
    // turned shape keeps its direction (along the world axis when they do not tell).
    core::DMat3 linear = occluder.linear;
    for (int axis = 0; axis < 3; ++axis)
        if (glm::length(linear[axis]) < 1.0e-9)
        {
            core::DVec3 across = glm::cross(linear[(axis + 1) % 3], linear[(axis + 2) % 3]);
            if (!(glm::length(across) > 1.0e-12))
            {
                across = core::DVec3(0.0);
                across[axis] = 1.0;
            }
            linear[axis] = glm::normalize(across) * 1.0e-3;
        }
    if (std::abs(glm::determinant(linear)) < 1.0e-18)
        return false;
    const core::DMat3 inverse = glm::inverse(linear);
    const core::DVec3 a = inverse * (from - occluder.position);
    const core::DVec3 b = inverse * (to - occluder.position);
    if (occluder.shape == OccluderShape::Mesh)
        return occluder.mesh && meshCrossed(a, b, *occluder.mesh);
    const core::DVec3 half = glm::max(glm::abs(core::DVec3(occluder.halfExtents)), core::DVec3(kThinnest));
    return occluder.shape == OccluderShape::Sphere ? sphereCrossed(a, b, core::DVec3(occluder.centre), half)
                                                   : boxCrossed(a, b, core::DVec3(occluder.centre), half);
}

Occlusion occlusionBetween(const core::DVec3 &source, const core::DVec3 &listener, std::span<const Occluder> occluders,
                           std::uint64_t owner)
{
    if (occluders.empty())
        return {};
    const core::DVec3 along = listener - source;
    const double length = glm::length(along);
    if (!(length > 1.0e-6))
        return {};
    const core::DVec3 direction = along / length;
    const core::DVec3 side =
        glm::normalize(glm::cross(direction, std::abs(direction.y) < 0.99 ? core::DVec3(0, 1, 0) : core::DVec3(1, 0, 0)));
    const core::DVec3 over = glm::cross(side, direction);
    const std::array<core::DVec3, 5> offsets{core::DVec3(0.0), side * kSpread, side * -kSpread, over * kSpread, over * -kSpread};
    double transmission = 0.0;
    double treble = 0.0;
    for (const core::DVec3 &offset : offsets)
    {
        double through = 1.0;
        double bright = 1.0;
        for (const Occluder &occluder : occluders)
        {
            if (owner != 0 && occluder.owner == owner)
                continue;
            if (!crosses(occluder, source + offset, listener + offset))
                continue;
            through *= std::clamp(static_cast<double>(occluder.transmission), 0.0, 1.0);
            bright *= 1.0 - std::clamp(static_cast<double>(occluder.muffle), 0.0, 1.0);
        }
        transmission += through;
        treble += bright;
    }
    const auto rays = static_cast<double>(offsets.size());
    return {static_cast<float>(transmission / rays), static_cast<float>(1.0 - treble / rays)};
}

OcclusionWorker::OcclusionWorker(std::shared_ptr<Mixer> mixer, double perSecond)
    : mixer_(std::move(mixer)), interval_(1.0 / std::clamp(perSecond, 1.0, 1000.0)), thread_([this] { run(); })
{
}

OcclusionWorker::~OcclusionWorker()
{
    {
        const std::lock_guard lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    thread_.join();
}

void OcclusionWorker::submit(OcclusionScene scene)
{
    {
        const std::lock_guard lock(mutex_);
        pending_ = std::move(scene);
    }
    wake_.notify_all();
}

void OcclusionWorker::run()
{
    std::unique_lock lock(mutex_);
    while (true)
    {
        wake_.wait(lock, [this] { return stop_ || pending_.has_value(); });
        if (stop_)
            return;
        const OcclusionScene scene = std::move(*pending_);
        pending_.reset();
        lock.unlock();
        for (const OcclusionScene::Source &source : scene.sources)
            mixer_->setOcclusion(source.id, occlusionBetween(source.position, scene.listener, scene.occluders, source.owner));
        ++computed_;
        lock.lock();
        // Not before the next turn, whatever is given meanwhile.
        if (wake_.wait_for(lock, std::chrono::duration<double>(interval_), [this] { return stop_; }))
            return;
    }
}

} // namespace orosmo::audio
