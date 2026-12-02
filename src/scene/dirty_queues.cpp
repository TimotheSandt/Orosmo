#include <orosmo/scene/dirty_queues.hpp>

#include <algorithm>
#include <atomic>
#include <utility>

namespace orosmo::scene
{

namespace
{
std::uint64_t nextId() noexcept
{
    static std::atomic<std::uint64_t> next{1};
    return next.fetch_add(1, std::memory_order_relaxed);
}
} // namespace

DirtyQueues::DirtyQueues() : id_(nextId()) {}

DirtyQueues::DirtyQueues(const DirtyQueues &other) : id_(nextId()) { *this = other; }

DirtyQueues &DirtyQueues::operator=(const DirtyQueues &other)
{
    if (this == &other)
        return *this;
    std::vector<std::unique_ptr<Queue>> copies;
    for (const auto &queue : other.queues_)
        copies.push_back(std::make_unique<Queue>(*queue));
    queues_ = std::move(copies);
    id_ = nextId();
    return *this;
}

DirtyQueues::DirtyQueues(DirtyQueues &&other) noexcept : queues_(std::move(other.queues_)), id_(nextId())
{
    other.queues_.clear();
    other.id_ = nextId();
}

DirtyQueues &DirtyQueues::operator=(DirtyQueues &&other) noexcept
{
    if (this == &other)
        return *this;
    queues_ = std::move(other.queues_);
    other.queues_.clear();
    id_ = nextId();
    other.id_ = nextId();
    return *this;
}

DirtyQueues::Queue &DirtyQueues::mine()
{
    // Dernière file utilisée par ce fil : le verrou n'est pris qu'au changement de monde ou au premier appel du fil.
    thread_local std::uint64_t cachedId = 0;
    thread_local Queue *cached = nullptr;
    if (cachedId == id_)
        return *cached;
    const std::lock_guard lock(mutex_);
    const std::thread::id self = std::this_thread::get_id();
    const auto found = std::find_if(queues_.begin(), queues_.end(), [&](const auto &q) { return q->owner == self; });
    if (found != queues_.end())
        cached = found->get();
    else
    {
        queues_.push_back(std::make_unique<Queue>());
        queues_.back()->owner = self;
        cached = queues_.back().get();
    }
    cachedId = id_;
    return *cached;
}

void DirtyQueues::push(std::uint32_t index) { mine().items.push_back(index); }

void DirtyQueues::reserveOne()
{
    std::vector<std::uint32_t> &items = mine().items;
    if (items.size() == items.capacity())
        items.reserve(std::max<std::size_t>(16, items.capacity() * 2));
}

void DirtyQueues::drainInto(std::vector<std::uint32_t> &out)
{
    out.reserve(out.size() + size());
    for (const auto &queue : queues_)
    {
        out.insert(out.end(), queue->items.begin(), queue->items.end());
        queue->items.clear();
    }
}

void DirtyQueues::clear() noexcept
{
    for (const auto &queue : queues_)
        queue->items.clear();
}

std::size_t DirtyQueues::size() const noexcept
{
    std::size_t total = 0;
    for (const auto &queue : queues_)
        total += queue->items.size();
    return total;
}

} // namespace orosmo::scene
